# Precision Improvements: 四项精度改进设计

## 目标

提升 fs-observer 已追踪数据的精度和价值，四项改进：
- A. 路径解析消除 `<unknown>`
- B. 块层延迟细分为 queue_wait + device_latency
- C. bio 合并/分裂标记
- D. 自适应 dirty_page_map 降低降级率

---

## 1. 数据结构变更

两个文件同步修改：`bpf/fs_observer.h` 和 `include/fs_observer.h`。

### struct bio_ctx（BPF 侧，bpf/fs_observer.h）

```c
struct bio_ctx {
    __u32 pid;
    __u32 dev;
    __u64 ino;
    __u64 dirty_ts;
    __u64 submit_ts;
    __u64 issue_ts;    // 新增: blk_mq_start_request 触发时打的时间戳
    __u64 sector;
    __u32 bytes;
    __u32 flags;       // 新增: BIO_FLAG_* 组合
};
```

### struct event（两侧同步）

```c
struct event {
    __u32 pid;
    __u32 dev;
    __u64 ino;
    __u64 sector;
    __u32 bytes;
    __u32 flags;       // 新增: 透传给用户态
    __u64 dirty_ts;
    __u64 submit_ts;
    __u64 issue_ts;    // 新增: 0 表示未细分（降级或 hook 未触发）
    __u64 complete_ts;
    __s32 error;
};
```

### flags 定义

```c
#define BIO_FLAG_SPLIT        (1 << 0)
#define BIO_FLAG_BACK_MERGE   (1 << 1)
#define BIO_FLAG_FRONT_MERGE  (1 << 2)
```

### enum config_key

不变。`CFG_MAX` 自动包含 CFG_DIRTY_MAP_SIZE + 1 = 3。

---

## 2. BPF 内核态改动（bpf/fs_observer.bpf.c）

所有新增 hook 已在 Fedora 43 / kernel 6.17.1 上验证可用。

### 2.1 新增 hook: kprobe/blk_mq_start_request（块层延迟细分）

`blk_mq_start_request` 在 request 被分发给设备驱动时调用，参数为 `struct request *rq`。
一个 request 可能包含多个合并后的 bio（通过 `rq->bio` → `bi_next` 链）。
遍历链表（有界循环 max 8），查找 bio_map，更新 issue_ts。

```c
SEC("kprobe/blk_mq_start_request")
int BPF_KPROBE(trace_blk_mq_start_request, struct request *rq)
{
    struct bio *bio = BPF_CORE_READ(rq, bio);
    for (int i = 0; i < 8 && bio; i++) {
        __u64 bio_ptr = (__u64)bio;
        struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
        if (bctx) {
            struct bio_ctx updated = *bctx;
            updated.issue_ts = bpf_ktime_get_ns();
            bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
        }
        bio = BPF_CORE_READ(bio, bi_next);
    }
    return 0;
}
```

### 2.2 新增 hook: tp/block/block_split（分裂标记）

`TP_PROTO(struct request_queue *q, struct bio *bio, unsigned int nr_segs)`。
第二个参数是被分裂的原始 bio（分裂后 bio 指针不变，只是被截断）。
使用 raw tracepoint（`SEC("tp/block/block_split")`）以获取 bio 指针。

```c
SEC("tp/block/block_split")
int handle_split(struct bpf_raw_tracepoint_args *args)
{
    struct bio *bio = (void *)args->args[1];
    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (bctx) {
        struct bio_ctx updated = *bctx;
        updated.flags |= BIO_FLAG_SPLIT;
        bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
    }
    return 0;
}
```

### 2.3 新增 hook: tp/block/block_bio_backmerge（后向合并标记）

`TP_PROTO(struct request_queue *q, struct request *rq, struct bio *bio)`。
bio 被合并到已有 request 的尾部。标记 `BIO_FLAG_BACK_MERGE`。

```c
SEC("tp/block/block_bio_backmerge")
int handle_backmerge(struct bpf_raw_tracepoint_args *args)
{
    struct bio *bio = (void *)args->args[2];
    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (bctx) {
        struct bio_ctx updated = *bctx;
        updated.flags |= BIO_FLAG_BACK_MERGE;
        bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
    }
    return 0;
}
```

### 2.4 新增 hook: tp/block/block_bio_frontmerge（前向合并标记）

同 2.3 逻辑，标记 `BIO_FLAG_FRONT_MERGE`。

### 2.5 修改 hook: bio_endio

在构造 event 时透传新字段：

```c
e->issue_ts = bctx->issue_ts;
e->flags    = bctx->flags;
```

---

## 3. 用户态改动

### 3.1 路径解析改进（path_resolver.c）

**LRU 淘汰：** path_entry 加 `last_access` 计数器。capacity 满时，淘汰 `last_access` 最小的条目。

```c
struct path_entry {
    uint32_t dev;
    uint64_t ino;
    char     path[PATH_BUF_SIZE];
    uint64_t last_access;  // 新增：全局递增的访问序号
};
```

**按需扫描：** `main.c` 的 handle_event 在 lookup 返回 NULL 时，尝试扫描 `e->pid` 的 fd 目录。扫描由 path_resolver 内部去重。

**门控移除：** 删除 `main.c` 中的 `pid_set` 变量。无论是否指定 `-p`，都创建 path_resolver。按需扫描时，最多每 100ms 扫描同一个 PID 一次（用 `last_scan_ns` 去抖）。

### 3.2 stream 输出（stream_output.c）

新表头：
```
PID  DEV  FILE  CACHE_US  QUEUE_US  DEV_US  TOTAL_US  BYTES  ERR  FLAGS
```

队列和设备延迟计算：
- 当 `issue_ts > 0`：`queue_us = (issue_ts - submit_ts) / 1000`，`dev_us = (complete_ts - issue_ts) / 1000`
- 当 `issue_ts == 0`：QUEUE_US 和 DEV_US 显示 `-`，退化到旧行为

FLAGS 列：`S`=split, `B`=back merge, `F`=front merge，无标记时为空格。多标志用逗号分隔如 `S,B`。

### 3.3 histogram（histogram.c）

在 struct histogram 中新增 `queue_wait[HIST_SLOTS]` 和 `device_latency[HIST_SLOTS]`。
`histogram_record()` 中当 `issue_ts > 0` 时，分别计算 queue_wait 和 device_latency 的 log2 slot。
`histogram_print()` 中在 block_layer_latency 后打印两个新 section。

保留 block_layer_latency section（作为两段之和，方便快速了解块层整体延迟）。

### 3.4 HTML 报告（html_report.c）

瀑布图蓝色 bar 拆成两段：
- 深蓝 `#1565C0` queue_wait（submit → issue）
- 浅蓝 `#42A5F5` device_latency（issue → complete）

label 中加 flags 标记：
- `[S]` split，`[B]` back merge，`[F]` front merge

legend 增加 queue_wait 和 device_latency 两种颜色说明。

### 3.5 自适应 map 大小（bpf_loader.c）

```c
static uint32_t adaptive_dirty_map_size(void)
{
    // 读 /proc/meminfo 中 Dirty 字段（KB）
    // 转换为页数：dirty_pages = dirty_kb / 4 (4KB per page)
    // 加上 headroom：dirty_pages * 2
    // 钳位：min 262144, max 1048576
}
```

在 `bpf_load()` 中，当 `cfg->dirty_map_size == 0`（用户未指定 `-m`）时调用。

---

## 4. 测试

### 4.1 单元测试更新

| 测试文件 | 改动 |
|----------|------|
| test_path_resolver.c | 新增：LRU 淘汰边界测试、满容量插入 |
| test_stream_output.c | 更新表头/格式断言匹配新列；新增 normal event（issue_ts>0）、degraded（issue_ts=0）、flags 显示测试 |
| test_histogram.c | 新增 queue_wait/device_latency 记录和打印测试 |
| test_html_report.c | 新增拆分 bar 渲染、flags 标记、JSON 嵌入字段测试 |

### 4.2 集成测试新增场景

1. **多进程路径解析** — 两个 dd 进程同时写，验证流输出中 `<unknown>` 比例下降
2. **自适应 map** — 不传 `-m`，验证 map 大小 ≥ 默认 262144
3. **新表头格式** — 验证 stream 输出包含 `QUEUE_US` 和 `DEV_US` 列

### 4.3 不测试

- BPF 内核态新增 hook（由集成测试覆盖，与现有策略一致）

---

## 5. 向后兼容

- 老版 dmesg/bpftool 看不到新字段，不影响已有字段的解析
- 新 event 结构体字段是追加的，老字段偏移不变
- stream/histogram/HTML 输出格式变化 —— 这是 feature，不视为 break
