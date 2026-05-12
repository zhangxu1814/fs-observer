# fs-observer

基于 eBPF 的内核级异步写 I/O 延迟逐层归因工具——回答"一个写请求从应用到落盘，每一层耗时多少"。

## 快速开始

```bash
# 构建
make clean && make vmlinux && make fs_observer.bpf.o && make skeleton && make

# 运行（需要 root）
sudo ./fs-observer                     # 实时流式输出
sudo ./fs-observer -p 1234             # 按 PID 过滤
sudo ./fs-observer -o histogram        # 延迟直方图（Ctrl+C 显示）
sudo ./fs-observer -o html -f report.html  # HTML 瀑布图报告
```

依赖：`clang` `gcc` `bpftool` `libbpf-devel` `elfutils-libelf-devel` `zlib-devel`

## 原理

异步写的核心挑战是跨上下文关联：`write()` 只把数据写入 page cache 就返回，实际磁盘 I/O 由内核线程在几毫秒到几秒后异步完成，PID 在中间就丢失了。

fs-observer 用三个 eBPF kprobe hook 通过 page/folio 指针串联起完整链路：

```
__folio_mark_dirty()      → dirty_page_map[folio_ptr] = {pid, dirty_ts}
submit_bio()              → bio_map[bio_ptr] = 查表取回 {pid, dirty_ts} + submit_ts
bio_endio()               → ringbuf 发送 {pid, dirty_ts, submit_ts, complete_ts}
```

三项指标：

| 指标 | 计算 | 含义 |
|------|------|------|
| page_cache_residency | submit_ts − dirty_ts | 脏页在 page cache 中的驻留时间 |
| block_layer_latency | complete_ts − submit_ts | 块层排队 + 设备执行时间 |
| total_e2e | complete_ts − dirty_ts | 端到端延迟 |

## 输出模式

| 模式 | 说明 |
|------|------|
| `stream`（默认） | 实时表格输出，包含 PID、inode、路径、各层延迟 |
| `histogram` | log2 直方图聚合，Ctrl+C 打印分布 |
| `html` | Jaeger 风格瀑布图，适合离线分析 |

## 选项

| 参数 | 说明 |
|------|------|
| `-p PID` | 按 PID 过滤（0=全部） |
| `-d major:minor` | 按设备过滤（如 `8:0` 对应 sda） |
| `-m SIZE` | dirty_page_map 大小（默认 262144） |
| `-o MODE` | 输出模式：`stream` / `histogram` / `html` |
| `-f FILE` | HTML 输出文件（配合 `-o html`，默认 `report.html`） |
| `-h` | 帮助 |

## 测试

```bash
make test                              # 单元测试 + 集成测试
cd tests && make check                 # 仅单元测试（无需 root）
sudo ./tests/integration_test.sh       # 仅集成测试
```

## 已知限制

- 只追踪写路径，不覆盖读路径和 mmap 写入
- 路径显示可能为 `<unknown>`（目标进程已退出时）
- 高阶 folio（大页）场景未验证
- 块层延迟无法细分为队列等待和磁盘执行时间

## 更多文档

- 完整架构与设计：`docs/project-overview.md`
- 设计决策与实现计划：`docs/plans/`
- 开发指南：`CLAUDE.md`
