# fs-observer Baseline Measurement Design

## Motivation

当前 MVP 已完成开发，但在决定下一步方向之前，缺少真实负载下的延迟数据。先跑数据，用数据说话，再做优先级决策。

长期目标：端到端链路追踪覆盖 FUSE → page cache → 文件系统 → 块层 → dm-crypt → 物理磁盘。当前阶段先聚焦正常 I/O 流程，不打涉及 FUSE 或 dm-crypt 的场景。

## Goals

回答三个问题：

1. **各层延迟量级** — 4KB 写入的 page_cache_residency 和 block_layer_latency 量级是多少？
2. **降级事件比例** — 默认 262144 dirty_page_map 下 LRU 淘汰比例多大？
3. **工具稳定性** — 长时间运行是否有资源泄漏或 ring buffer 溢出？

## Test Load Matrix

| 场景 | 命令 | 目的 |
|------|------|------|
| 轻量 sync write | `dd if=/dev/zero of=/tmp/test bs=4K count=100 oflag=dsync` | 单次同步写延迟量级 |
| 中等 buffered write | `dd if=/dev/zero of=/tmp/test bs=1M count=1000 && sync` | 批量写 + writeback 模式 |
| 随机写 | `fio --rw=randwrite --bs=4k --size=100M --ioengine=sync --name=t` | 随机 I/O 延迟分布 |
| 持续高并发 | `fio --rw=write --bs=4k --size=1G --ioengine=libaio --iodepth=32 --name=t` | 高并发下 map 淘汰情况 |
| 空闲状态 | 无负载跑 60 秒 | 是否有后台 writeback 事件 |

每个场景用三种输出模式各跑一次：stream、histogram、html。

## Analysis Method

### 1. 延迟基线

从 histogram 输出提取三个指标的 P50/P99：
- page_cache_residency = submit_ts - dirty_ts
- block_layer_latency = complete_ts - submit_ts
- total_e2e = complete_ts - dirty_ts

### 2. 降级率

```
降级率 = dirty_ts == 0 的事件数 / 总事件数
```

评估阈值：< 5% 可接受，5%-30% 需调大 map，> 30% 自适应 map 成为高优。

### 3. 关键观察

- block_layer_latency 是否双峰（SSD vs HDD），决定是否需要 block_rq_issue hook 拆分排队和设备时间
- sync write 和 writeback 的 page_cache_residency 差异，理解 writeback 调度器行为
- ring buffer 溢出警告

## Execution Steps

1. 确认开发机环境：内核版本、BTF 可用性、编译 fs-observer、单元测试通过
2. 按矩阵依次执行 5 个场景，记录命令和结果
3. 整理 baseline 报告
4. 用数据决策下一步方向

## Decision Framework (未来参考)

| 观察到的情况 | 可能方向 |
|-------------|---------|
| block_layer_latency 占 >70% total_e2e | 优先 block_rq_issue hook |
| 降级率 >20% | 自适应 map 大小 |
| page_cache_residency 极低 | tracepoint:writeback:* |
| FUSE + __folio_mark_dirty 无事件 | 排查 dirty 路径，换 hook 点 |
| 数据质量好 | 准备加 read path 和 dm-crypt 层 |
