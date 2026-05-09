# Baseline Measurement Implementation Plan

> **For Claude:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task.

**Goal:** 在正常 I/O 负载下采集 fs-observer 的延迟数据，建立 baseline，为后续功能优先级决策提供依据。

**Architecture:** 纯执行任务——环境验证 → 5 个测试场景 × 3 种输出模式 → 数据汇总分析。不涉及代码修改。

**Tech Stack:** fs-observer（已编译）、dd、fio、bash 脚本记录结果

---

### Task 1: 环境验证

**Files:**
- 无新建/修改文件

**Step 1: 检查内核和 BTF**

```bash
uname -r
ls -la /sys/kernel/btf/vmlinux
```
Expected: 内核 >= 5.10，vmlinux 文件存在。

**Step 2: 检查依赖工具**

```bash
which dd fio sync
```
Expected: `dd` 和 `sync` 必然存在，`fio` 若缺失则安装 `fio`。

**Step 3: 编译 fs-observer 并跑单元测试**

```bash
cd D:/projects/fs-observer && make clean && make
cd tests && make check
```
Expected: 编译成功，4 个单元测试全部通过。

**Step 4: 验证 root 权限可用**

```bash
sudo whoami
```
Expected: root。

**Step 5: 快速冒烟测试——确认能抓到事件**

```bash
# 终端 1
sudo ./fs-observer &
# 终端 2
dd if=/dev/zero of=/tmp/smoke_test bs=4K count=10 oflag=dsync
# 终端 1 应能看到事件输出
sudo kill %1
```

---

### Task 2: 场景 1 — 轻量 sync write

**Files:**
- 结果记录到 `docs/plans/baseline-results/scenario-1-sync-write.md`

**Step 1: 创建结果目录**

```bash
mkdir -p docs/plans/baseline-results
```

**Step 2: Stream 模式**

```bash
sudo ./fs-observer -o stream > /tmp/s1-stream.txt 2>&1 &
OBSERVER_PID=$!
sleep 1
dd if=/dev/zero of=/tmp/s1-test bs=4K count=100 oflag=dsync 2>&1
sleep 2
sudo kill $OBSERVER_PID 2>/dev/null
wc -l /tmp/s1-stream.txt
```
Expected: 事件行数 ≈ 100（dsync 每 4K 一次写）。

**Step 3: Histogram 模式**

```bash
sudo timeout 10 ./fs-observer -o histogram > /tmp/s1-hist.txt 2>&1 &
sleep 1
dd if=/dev/zero of=/tmp/s1-test bs=4K count=100 oflag=dsync 2>&1
sleep 5  # 等待 histogram 模式收到 SIGTERM 后输出
cat /tmp/s1-hist.txt
```
Expected: 输出三个延迟分布段。

**Step 4: HTML 模式**

```bash
sudo timeout 10 ./fs-observer -o html -f /tmp/s1-report.html 2>&1 &
sleep 1
dd if=/dev/zero of=/tmp/s1-test bs=4K count=100 oflag=dsync 2>&1
sleep 5
ls -la /tmp/s1-report.html
```
Expected: HTML 文件生成，文件大小 > 0。

**Step 5: 汇总场景 1 结果**

记录到 `docs/plans/baseline-results/scenario-1-sync-write.md`：事件数、降级事件数、三个延迟的大致范围。

---

### Task 3: 场景 2 — 中等 buffered write

**Files:**
- 结果记录到 `docs/plans/baseline-results/scenario-2-buffered-write.md`

**Step 1: Stream 模式**

```bash
sudo ./fs-observer -o stream > /tmp/s2-stream.txt 2>&1 &
OBSERVER_PID=$!
sleep 1
dd if=/dev/zero of=/tmp/s2-test bs=1M count=1000 2>&1 && sync
sleep 5
sudo kill $OBSERVER_PID 2>/dev/null
wc -l /tmp/s2-stream.txt
```
Expected: sync 触发大量 writeback，事件数 >> 场景 1。

**Step 2: Histogram 模式**

```bash
sudo timeout 15 ./fs-observer -o histogram > /tmp/s2-hist.txt 2>&1 &
sleep 1
dd if=/dev/zero of=/tmp/s2-test bs=1M count=1000 2>&1 && sync
sleep 10
cat /tmp/s2-hist.txt
```

**Step 3: HTML 模式**

```bash
sudo timeout 15 ./fs-observer -o html -f /tmp/s2-report.html 2>&1 &
sleep 1
dd if=/dev/zero of=/tmp/s2-test bs=1M count=1000 2>&1 && sync
sleep 10
ls -la /tmp/s2-report.html
```

**Step 4: 汇总场景 2 结果**

关注 page_cache_residency（buffered write 从 dirty 到 writeback 的延迟）。

---

### Task 4: 场景 3 — 随机写

**Files:**
- 结果记录到 `docs/plans/baseline-results/scenario-3-randwrite.md`

**Step 1: Stream 模式**

```bash
sudo ./fs-observer -o stream > /tmp/s3-stream.txt 2>&1 &
OBSERVER_PID=$!
sleep 1
fio --name=t --filename=/tmp/s3-test --rw=randwrite --bs=4k --size=100M --ioengine=sync --end_fsync=1 2>&1
sleep 2
sudo kill $OBSERVER_PID 2>/dev/null
wc -l /tmp/s3-stream.txt
```

**Step 2: Histogram 模式**

```bash
sudo timeout 30 ./fs-observer -o histogram > /tmp/s3-hist.txt 2>&1 &
sleep 1
fio --name=t --filename=/tmp/s3-test --rw=randwrite --bs=4k --size=100M --ioengine=sync --end_fsync=1 2>&1
sleep 10
cat /tmp/s3-hist.txt
```

**Step 3: HTML 模式**

```bash
sudo timeout 30 ./fs-observer -o html -f /tmp/s3-report.html 2>&1 &
sleep 1
fio --name=t --filename=/tmp/s3-test --rw=randwrite --bs=4k --size=100M --ioengine=sync --end_fsync=1 2>&1
sleep 10
ls -la /tmp/s3-report.html
```

**Step 4: 汇总场景 3 结果**

关注随机 I/O 的 block_layer_latency 是否比顺序写高。

---

### Task 5: 场景 4 — 持续高并发写

**Files:**
- 结果记录到 `docs/plans/baseline-results/scenario-4-high-concurrency.md`

**Step 1: Stream 模式**

```bash
sudo ./fs-observer -o stream > /tmp/s4-stream.txt 2>&1 &
OBSERVER_PID=$!
sleep 1
fio --name=t --filename=/tmp/s4-test --rw=write --bs=4k --size=1G --ioengine=libaio --iodepth=32 --numjobs=1 --end_fsync=1 2>&1
sleep 2
sudo kill $OBSERVER_PID 2>/dev/null
wc -l /tmp/s4-stream.txt
grep -c "degraded" /tmp/s4-stream.txt || true
```

**Step 2: Histogram 模式**

```bash
sudo timeout 60 ./fs-observer -o histogram > /tmp/s4-hist.txt 2>&1 &
sleep 1
fio --name=t --filename=/tmp/s4-test --rw=write --bs=4k --size=1G --ioengine=libaio --iodepth=32 --numjobs=1 --end_fsync=1 2>&1
sleep 15
cat /tmp/s4-hist.txt
```

**Step 3: HTML 模式**

```bash
sudo timeout 60 ./fs-observer -o html -f /tmp/s4-report.html 2>&1 &
sleep 1
fio --name=t --filename=/tmp/s4-test --rw=write --bs=4k --size=1G --ioengine=libaio --iodepth=32 --numjobs=1 --end_fsync=1 2>&1
sleep 15
ls -la /tmp/s4-report.html
```

**Step 4: 汇总场景 4 结果**

重点统计降级率：`dirty_ts=0` 事件占比。高并发下 dirty_page_map 可能不够。

---

### Task 6: 场景 5 — 空闲状态

**Files:**
- 结果记录到 `docs/plans/baseline-results/scenario-5-idle.md`

**Step 1: 运行 60 秒，观察后台 writeback**

```bash
sudo timeout 60 ./fs-observer -o stream > /tmp/s5-stream.txt 2>&1
wc -l /tmp/s5-stream.txt
cat /tmp/s5-stream.txt
```
Expected: 大多数系统在空闲时有少量后台 writeback 事件。

**Step 2: Histogram 模式（空闲）**

```bash
sudo timeout 60 ./fs-observer -o histogram > /tmp/s5-hist.txt 2>&1
cat /tmp/s5-hist.txt
```

---

### Task 7: 数据汇总分析

**Files:**
- 创建 `docs/plans/baseline-results/summary.md`

**Step 1: 统计各场景事件数和降级率**

对每个场景的 stream 输出：
```bash
echo "=== Scenario 1 ===" && wc -l /tmp/s1-stream.txt
echo "=== Scenario 2 ===" && wc -l /tmp/s2-stream.txt
echo "=== Scenario 3 ===" && wc -l /tmp/s3-stream.txt
echo "=== Scenario 4 ===" && wc -l /tmp/s4-stream.txt
echo "=== Scenario 5 ===" && wc -l /tmp/s5-stream.txt
```

**Step 2: 提取各场景 histogram 的关键数据**

对每个 histogram 输出，记录三个指标的分箱范围（最有数据的那几个桶的 range）。

**Step 3: 整理 baseline 报告**

在 `docs/plans/baseline-results/summary.md` 中填写：

```markdown
# fs-observer I/O Latency Baseline

## 测试环境
- 内核版本: <uname -r 输出>
- 存储设备: <SSD/HDD>
- 文件系统: <ext4/xfs/...>
- 日期: 2026-05-09

## 各场景结果

| 场景 | 事件数 | 降级率 | page_cache P50 | page_cache P99 | block_layer P50 | block_layer P99 | total_e2e P50 |
|------|--------|--------|----------------|----------------|-----------------|-----------------|---------------|
| 1. sync write | | | | | | | |
| 2. buffered write | | | | | | | |
| 3. randwrite | | | | | | | |
| 4. high concurrency | | | | | | | |
| 5. idle | | | | | | | |

## 结论

1. **最大瓶颈层**: <page_cache / block_layer>
2. **降级率是否可接受**: <是/否>
3. **是否需要 block_rq_issue hook**: <是/否>
4. **当前 hook 点是否够用**: <是/否>
```

**Step 4: 清理临时文件**

```bash
rm -f /tmp/s1-test /tmp/s2-test /tmp/s3-test /tmp/s4-test /tmp/smoke_test
```

**Step 5: 提交结果**

```bash
git add docs/plans/baseline-results/
git commit -m "docs: add I/O latency baseline measurement results"
```

---

### Task 8: 决策——下一步方向

基于 summary.md 的结论，对照决策框架确定高优工作：

| 观察到的情况 | 可能方向 |
|-------------|---------|
| block_layer_latency 占 >70% total_e2e | 优先 `block_rq_issue` hook |
| 降级率 >20% | 自适应 dirty_page_map 大小 |
| page_cache_residency 极低 | tracepoint:writeback:* |
| 数据质量好 | 准备加 read path，然后 dm-crypt 层 |

将决策写入新的设计文档或更新 project-overview 中的 future work 优先级。
