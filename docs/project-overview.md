# fs-observer 项目文档

## 1. 设计目标

构建一个 eBPF 内核级 I/O 延迟分析工具，对 Linux I/O 栈上每个写请求提供**逐层延迟归因**——回答"一个写请求从应用到落盘，每一层耗时多少"。

类比分布式追踪（Jaeger/Zipkin）在微服务中的链路追踪，fs-observer 实现的是**内核 I/O 栈的链路追踪**。

### 核心问题

异步写的跨上下文关联：`write()` 系统调用只将数据写入 page cache 就返回，实际的磁盘 I/O 由内核线程 `flush-` 在几毫秒到几秒后异步完成。PID 在 `mark_buffer_dirty()` 阶段就丢失了，后续的 writeback 和块层执行完全在不同的进程上下文中。

### 目标指标

```
page_cache_residency = submit_ts  - dirty_ts     脏页在 page cache 中的驻留时间
block_layer_latency  = complete_ts - submit_ts    块层排队 + 设备执行时间
total_e2e            = complete_ts - dirty_ts     端到端延迟
```

---

## 2. 当前架构

### 技术栈

- **内核态 eBPF 程序**：C，clang -target bpf 编译，BPF CO-RE（编译一次到处运行）
- **用户态工具**：C，gcc 编译，libbpf 加载 BPF 程序
- **构建**：Makefile，bpftool 生成 skeleton

### 项目结构

```
fs-observer/
├── bpf/
│   ├── fs_observer.bpf.c    eBPF 程序（3 个 kprobe hook）
│   ├── fs_observer.h        内核态/用户态共享数据结构
│   └── vmlinux.h            内核 BTF 类型定义（gitignore，运行时生成）
├── src/
│   ├── main.c               CLI 入口、参数解析、事件循环
│   ├── bpf_loader.c/h       libbpf skeleton 加载/配置/附加
│   ├── event_handler.c/h    ring buffer 事件消费
│   ├── stream_output.c/h    实时流式输出
│   ├── histogram.c/h        log2 延迟直方图聚合
│   ├── html_report.c/h      Jaeger 风格 HTML 瀑布图生成
│   ├── path_resolver.c/h    /proc/<pid>/fd/ 扫描，inode→路径
│   └── fs_observer.skel.h   libbpf 自动生成（gitignore）
├── include/
│   └── fs_observer.h        用户态公共头文件
├── tests/
│   ├── Makefile              测试编译规则
│   ├── test_histogram.c      histogram 单元测试（6 用例）
│   ├── test_stream_output.c  stream_output 单元测试（5 用例）
│   ├── test_path_resolver.c  path_resolver 单元测试（4 用例）
│   ├── test_html_report.c    html_report 单元测试（5 用例）
│   └── integration_test.sh   端到端集成测试（6 场景）
├── docs/
│   └── plans/               设计文档和实现计划
└── Makefile
```

### eBPF 关联链路

```
用户进程 (PID=1234)                     内核线程 (flush-/kworker)
────────────────────                    ────────────────────────
write()
  → __folio_mark_dirty()
    folio 指针存入 dirty_page_map
    └─ {pid=1234, dirty_ts=T1}

                                        ...几毫秒到几秒后...

                                        submit_bio()
                                          bio_vec[0].bv_page 查 dirty_page_map
                                          └─ 取回 {pid=1234, T1}
                                          bio 指针存入 bio_map
                                          └─ {pid=1234, T1, submit_ts=T2}

                                        bio_endio()
                                          bio 指针查 bio_map
                                          └─ 取回完整上下文
                                          → ring buffer emit event
                                          └─ {pid=1234, T1, T2, complete_ts=T3}
```

### BPF Map 设计

| Map | 类型 | 大小 | Key | Value | 生命周期 |
|-----|------|------|-----|-------|---------|
| dirty_page_map | LRU_HASH | 可配置（默认 262144） | folio 指针 (u64) | dirty_ctx {pid, dirty_ts, ino, dev} | dirty 写入 → submit_bio 读取 |
| bio_map | HASH | 16384 | bio 指针 (u64) | bio_ctx {pid, dirty_ts, submit_ts, sector, ...} | submit_bio 写入 → bio_endio 读取删除 |
| events | RINGBUF | 4MB | — | event {pid, ino, sector, dirty_ts, submit_ts, complete_ts, error} | bio_endio 写入 → 用户态消费 |
| config_map | ARRAY | 4 | u32 索引 | u64 值 | 用户态写入（PID 过滤、设备过滤） |

### 降级机制

dirty_page_map 使用 LRU_HASH，当同时存在的脏页数超过 map 容量时，最早未被访问的条目被淘汰。淘汰后的 writeback 事件变为**降级事件**：
- pid = 0（不知道谁弄脏的）
- dirty_ts = 0（无法计算 page_cache_residency）
- 块层延迟、inode、设备信息仍然可用

---

## 3. 实现思路

### 3.1 为什么用 page_ptr 做关联 key

dirty page 在被 writeback 之前不会被内核回收（page cache 基本语义保证）。writeback 代码从 address_space 中取出脏页，通过 `bio_add_page()` 将同一个 page 指针放入 bio_vec。因此从 `__folio_mark_dirty` 到 `submit_bio`，page/folio 指针始终有效且不变。

实际实现中，hook 1 用的是 folio 指针（现代内核 5.x+ 的 `__folio_mark_dirty`），hook 2 用的是 `bio_vec[0].bv_page`。对于 order-0 folio（4KB 页，绝大多数场景），folio 指针 == page 指针，关联成立。

### 3.2 为什么用 bio_endio 而不是 block_rq_complete

块层会合并（merge）多个 bio 为一个 request。如果用 `block_rq_complete` 追踪，合并后的 request 只保留起始 sector，其他被合并的 bio 的 sector 在 map 中找不到匹配项。

`bio_endio()` 在每个 bio 完成时都会被独立调用——即使 bio 被合并进 request，完成时仍然逐个 bio 调用 bio_endio，每个 bio 保留原始指针。这样 bio 指针作为 map key 在整个生命周期中保持有效。

### 3.3 bio 分裂的处理

当一个 bio 被 `blk_queue_split()` 分裂为两个 bio 时：
- 原始 bio 被截断，保留第一段（指针不变）
- 新 bio 由分裂创建
- 新 bio 的 `submit_bio()` 递归调用，触发 kprobe
- kprobe 处理新 bio 时，通过 `bio_vec[0].bv_page` 查 dirty_page_map 获取 pid 和 dirty_ts
- 两个 bio 各自独立存入 bio_map，各自在 bio_endio 时触发事件

### 3.4 从 mark_buffer_dirty 到 __folio_mark_dirty

初始设计使用 `mark_buffer_dirty`（buffer_head 路径），但实测发现这个内核（5.14.0，RHEL 9）的 ext4 写入路径已经迁移到 folio 框架，`mark_buffer_dirty` 不再被调用。改为 hook `__folio_mark_dirty` 后成功捕获事件。

这是一个重要的版本兼容性问题：不同内核版本的 dirty 标记路径可能不同，需要根据目标内核调整 hook 点。

---

## 4. CLI 用法

```bash
# 实时流式输出（默认）
sudo ./fs-observer

# 按 PID 过滤
sudo ./fs-observer -p 1234

# 直方图模式（Ctrl+C 显示分布）
sudo ./fs-observer -o histogram

# HTML 瀑布图报告
sudo ./fs-observer -o html -f /tmp/report.html

# 自定义 dirty_page_map 大小
sudo ./fs-observer -m 524288

# 按设备过滤（major:minor 十六进制）
sudo ./fs-observer -d 0xfd00
```

---

## 5. 测试

### 运行方式

```bash
make test                # 单元测试 + 集成测试
cd tests && make check   # 仅单元测试（无需 root）
sudo ./tests/integration_test.sh  # 仅集成测试（需要 root）
```

依赖：`libcmocka-devel`。

### 单元测试（cmocka）

覆盖用户态 4 个核心模块，共 20 个测试用例。每个测试文件与对应源文件编译链接，不需要加载 BPF 程序或 root 权限。

| 测试文件 | 被测模块 | 用例数 | 覆盖要点 |
|----------|----------|--------|----------|
| `test_histogram.c` | `histogram.c` | 6 | 初始化清零、正常/降级事件记录、多事件累积、空/有数据打印 |
| `test_stream_output.c` | `stream_output.c` | 5 | 表头列名、正常事件格式、降级标记 `[degraded]`、路径显示 |
| `test_path_resolver.c` | `path_resolver.c` | 4 | 创建/销毁、空查询、无效 PID 扫描、自身 PID 扫描 |
| `test_html_report.c` | `html_report.c` | 5 | 初始化、记录计数、批量记录、HTML 文件生成、JSON 数据嵌入 |

### 集成测试（bash）

6 个端到端场景，启动真实的 fs-observer 进程，用 `dd` 产生 I/O 负载，验证各输出模式的正确性：

1. **Stream 模式基本写检测** — 验证表头和数据行
2. **Histogram 模式** — 验证三个延迟分布段（page_cache_residency、block_layer_latency、total_e2e）
3. **HTML 模式** — 验证报告文件生成、DOCTYPE 和标题
4. **PID 过滤** — 验证 `-p` 参数不崩溃
5. **小 map 运行** — 验证 `-m 16` 极端参数正常工作
6. **BPF 清理** — 验证退出后无残留 BPF 程序

### 不测试的部分

| 模块 | 原因 |
|------|------|
| eBPF 内核态程序（`bpf/fs_observer.bpf.c`） | 无 BPF 单元测试框架，由集成测试覆盖 |
| `event_handler.c` | 依赖真实 BPF ring buffer，由集成测试覆盖 |
| `bpf_loader.c` | 依赖真实内核 BPF 子系统，由集成测试覆盖 |

---

## 6. 已知限制

| 限制 | 原因 | 影响 |
|------|------|------|
| 路径显示 `<unknown>` | path_resolver 只扫描指定 PID，无 PID 过滤时未扫描 | 需要改进扫描策略 |
| 高阶 folio 未验证 | order-0 folio 指针 == page 指针，高阶 folio 可能不同 | 大页场景可能关联失败 |
| 只追踪写路径 | MVP 范围 | 读取延迟未覆盖 |
| 不覆盖 mmap 写入 | mmap 走 page fault 路径，不经过 `__folio_mark_dirty` | mmap 写入的 I/O 无法归因 |
| 块层无法细分队列等待和设备时间 | 缺少 `block_rq_issue` hook | 块层延迟是一个整体值 |

---

## 7. 后续改进与新增功能

### 6.1 高优先级

**读取路径全链路追踪**

读取是同步路径（syscall → VFS → page cache miss → ext4 → block → disk），不需要跨上下文关联，实现难度低。可以复用现有的 bio_map + ring buffer 基础设施，只需增加：
- `vfs_read` / `ext4_file_read_iter` 入口 hook 记录 pid 和开始时间
- `bio_endio` 中区分读/写（通过 `bio->bi_opf` 的 `REQ_OP_WRITE` 标志）

**路径解析改进**

当前路径显示 `<unknown>` 的原因：
1. 无 PID 过滤时，path_resolver 不知道扫描哪个进程
2. 有 PID 过滤时，dd 等短命进程可能在扫描前就退出了

改进方案：
- 在 event 中携带 pid，用户态收到事件后按需扫描 `/proc/<pid>/fd/`
- 维护一个全局的 inode→path 缓存，定期更新
- 可选：hook `fd_install` 在文件打开时就记录 inode→path 映射（ioflame 的方案）

**块层延迟细分**

增加 `block_rq_issue` tracepoint hook，将 block_layer_latency 拆分为：
- `queue_wait = issue_ts - submit_ts`（块层调度器排队时间）
- `device_latency = complete_ts - issue_ts`（设备驱动+磁盘执行时间）

### 6.2 中优先级

**mmap 写入追踪**

mmap 写入通过 page fault 触发，不经过 `__folio_mark_dirty`，而是走 `set_page_dirty` / `filemap_dirty_folio`。需要增加 hook：
- `filemap_dirty_folio` 或 `__set_page_dirty_nobuffers`
- 从 folio/page 中提取 mapping→host→inode 信息

**I/O 合并/分裂可视化**

当前合并/分裂的事件仍然能被追踪到，但用户无法区分：
- 一次 writeback 生成了一个 bio 还是被合并了
- 一个大 bio 是否被分裂了

改进：利用 `block:block_bio_backmerge` / `block:block_bio_frontmerge` / `block:block_split` tracepoint 在事件中标记合并/分裂。

**自适应 map 大小**

根据 `/proc/meminfo` 中的 `Dirty` 字段和 `vm.dirty_ratio` 动态调整 dirty_page_map 大小，避免不必要的 LRU 淘汰或内存浪费。

### 6.3 长期方向

**用户态迁移到 Go 或 Rust**

用户态逻辑简单（加载 BPF、消费事件、路径解析、输出），但 C 的字符串处理和错误管理比较繁琐。内核态 eBPF 程序仍保持 C，用户态可用 Go（cilium/ebpf）或 Rust（libbpf-rs）重写。

**多文件系统支持**

当前仅测试 ext4。需要验证 xfs、btrfs 的写入路径：
- xfs 可能使用 `iomap_dirty_folio` 而不是 `filemap_dirty_folio`
- btrfs 有自己的 writeback 机制

**实时 TUI 界面**

ncurses/终端 UI 实时显示：
- 滚动的事件流
- 实时更新的延迟直方图
- 按 PID/文件/设备的聚合视图

**容器/ cgroup 支持**

利用 `bio->bi_cgroup` 字段做容器级 I/O 归因，适配 Kubernetes 环境。

---

## 8. 参考资源

### 学术论文

| 论文 | 方法 | 关键发现 |
|------|------|---------|
| ReLayTracer (arXiv:1906.07124) | 修改内核传播 request ID | 精确关联但需 29 行内核补丁，仅覆盖读路径 |
| EZIOTracer (HAL:hal-03276036) | 事后时间戳+线程ID合并 | 纯 eBPF，异步写关联断裂，开销 2-26% |
| XRP (OSDI '22) | eBPF in-kernel storage functions | 展示了逐层延迟分解的可行性 |
| Rearchitecting Linux Storage Stack (OSDI '21) | 分析 Linux 存储栈逐层延迟膨胀 | 量化了各层的延迟贡献 |

### 相关工具

| 工具 | 定位 | 与 fs-observer 的关系 |
|------|------|----------------------|
| ioflame | 块层 I/O 字节计数归因到文件 | 关联机制相似，但不做延迟分析 |
| biosnoop (BCC) | 块层单次 I/O 延迟 | 单层观测，无跨层关联 |
| biolatency (BCC) | 块层延迟直方图 | 单层聚合，无文件归因 |
| ext4slower (BCC) | ext4 层慢 I/O | 单层，无块层信息 |
| fileslower (BCC) | VFS 层慢 I/O | 同步路径，无异步写覆盖 |
