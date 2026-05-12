# fs-observer: Async Write End-to-End I/O Latency Tracer

## Overview

A pure C + libbpf tool that traces async write I/O requests across the Linux kernel I/O stack, providing per-layer latency attribution from page dirtying through block device completion. The goal is to answer: "where exactly is the time spent?" for each write I/O — similar to distributed tracing (Jaeger/Zipkin) but for the kernel I/O path.

## Tech Stack

- **Kernel-side**: C eBPF programs, compiled with clang -target bpf, using BPF CO-RE
- **User-side**: C with libbpf, libelf, zlib
- **Build**: Makefile (clang for BPF, gcc for user-space, bpftool for skeleton generation)

## MVP Scope

- **Async write path only**: trace from `mark_buffer_dirty()` through writeback to `bio_endio()`
- Read path and mmap I/O are out of scope for MVP

## Correlation Strategy: Two-Level Page Pointer Association

### Link 1: mark_buffer_dirty → submit_bio (via page_ptr)

Dirty pages are pinned in page cache (kernel guarantees dirty pages are not reclaimed before writeback). The writeback code takes the same page from address_space and places it into bio_vec via `bio_add_page()`. The page pointer is identical at both points.

### Link 2: submit_bio → bio_endio (via bio_ptr)

When bios are merged into a request, each bio struct is preserved and `bio_endio()` is called per-bio at completion. This avoids the sector-mismatch problem that `block_rq_complete` has with merged bios. When bios are split, the recursive `submit_bio()` call triggers our kprobe again, handling the new bio independently.

## eBPF Hook Points

### Hook 1: mark_buffer_dirty (kprobe)

- **When**: write() path, page marked dirty
- **Context**: user process PID available
- **Action**: `dirty_page_map[page_ptr] = {pid, dirty_ts, ino, dev}`

### Hook 2: submit_bio (kprobe)

- **When**: writeback thread submits bio to block layer
- **Context**: flush-/kworker thread, PID unavailable (use lookup)
- **Action**:
  1. `bio_vec[0].bv_page` → lookup `dirty_page_map` → get {pid, dirty_ts}
  2. Same page → `page->mapping->host->i_ino` → get inode
  3. `bio_map[bio_ptr] = {pid, dirty_ts, submit_ts, ino, sector, bytes}`

### Hook 3: bio_endio (kprobe)

- **When**: bio completion (per-bio, even when merged)
- **Action**:
  1. Lookup `bio_map[bio_ptr]` → get full context
  2. Emit event to ringbuf: `{pid, ino, dev, sector, bytes, dirty_ts, submit_ts, complete_ts, error}`
  3. Delete `bio_map[bio_ptr]`

## Latency Breakdown

```
page_cache_residency = submit_ts  - dirty_ts     (time page stayed dirty in cache)
block_layer_latency  = complete_ts - submit_ts    (queue wait + device execution)
total_e2e            = complete_ts - dirty_ts     (end-to-end)
```

Note: For MVP, block_queue_wait and device_latency are combined into block_layer_latency. `block_rq_issue` can be added later to split them.

## BPF Map Design

### dirty_page_map (LRU_HASH)

- **Purpose**: page_ptr → dirty context
- **Key**: `u64 page_ptr`
- **Value**: `struct dirty_ctx { u32 pid; u32 tgid; u64 dirty_ts; u64 ino; u32 dev; }`
- **Lifecycle**: written at mark_buffer_dirty, read at submit_bio
- **Size**: runtime configurable via CLI `-m`, default 262144 (covers ~1GB dirty pages)
- **Eviction**: LRU auto-evicts when full; evicted entries cause degraded events (pid=0)

### bio_map (HASH)

- **Purpose**: bio_ptr → full I/O context
- **Key**: `u64 bio_ptr`
- **Value**: `struct bio_ctx { u32 pid; u64 ino; u32 dev; u64 dirty_ts; u64 submit_ts; u64 sector; u32 bytes; }`
- **Lifecycle**: written at submit_bio, read+deleted at bio_endio
- **Size**: 16384 entries (bio lifetime is microseconds to milliseconds)
- **Leak handling**: user-space periodic cleanup for orphaned entries

### events (RINGBUF)

- **Purpose**: send completion events to user-space
- **Size**: 4MB
- **Overflow**: discard new events, user-side warning counter

### Event Structure

```c
struct event {
    u32 pid;
    u32 dev;
    u64 ino;
    u64 sector;
    u32 bytes;
    u64 dirty_ts;
    u64 submit_ts;
    u64 complete_ts;
    s32 error;
};
```

## User-Space Architecture

### CLI Interface

```
fs-observer [options]
  -p PID     Filter by target process
  -d DEV     Filter by target device (e.g. sda)
  -m SIZE    dirty_page_map size (default: 262144)
  -o FORMAT  Output format: stream (JSON) | histogram | html
  -i N       Histogram interval in seconds
```

### Components

1. **main.c** — CLI parsing, signal handling (Ctrl+C for summary)
2. **bpf_loader.c** — libbpf skeleton load/attach/cleanup, configurable map sizes
3. **event_handler.c** — ring_buffer__poll() loop, event callback dispatch
4. **path_resolver.c** — periodic /proc/<pid>/fd/ scanning, ino→path mapping
5. **stream_output.c** — JSON stream output (one JSON object per line)
6. **histogram.c** — per-layer latency histogram aggregation
7. **html_report.c** — Jaeger-style waterfall HTML generation

### inode → Path Resolution

Active scanning strategy: background thread scans `/proc/<pid>/fd/` every N seconds, `readlink` each fd, `stat` for inode number, builds ino→path cache. For degraded events (pid=0), falls back to scanning all visible processes.

## Output Formats

### JSON Stream

```json
{"pid":1234,"file":"/data/log.txt","dev":"sda","sector":102400,"bytes":4096,"layers":[{"name":"page_cache","ns":3420500000},{"name":"block_layer","ns":835100000}],"total_ns":4255510000,"error":0}
```

### HTML Waterfall (Jaeger-style)

Standalone HTML file with embedded JavaScript. Each I/O request rendered as a horizontal bar, color-coded by layer. Click to expand details. No backend service required.

### Terminal ASCII Waterfall (optional)

```
  cache_resident  blk_layer
  |=============|===============|  4255ms  pid=1234 /data/log.txt
  |=======|===========|          2100ms  pid=1234 /data/log.txt
  |       |===============|      950ms   pid=0     /data/log.txt (degraded)
```

## Degraded Events

When dirty_page_map LRU evicts an entry before writeback:
- `pid = 0` (unknown dirtier)
- `dirty_ts = 0` (no page_cache_residency)
- Still available: ino, dev, sector, bytes, submit_ts, complete_ts, block_layer_latency
- Output marks these as degraded (e.g., "degraded" flag in JSON, gray color in HTML)

## Edge Cases

| Scenario | Handling |
|----------|----------|
| Target process exits during trace | PID filter becomes inactive, continue tracing or wait |
| dirty_page_map LRU eviction | Degraded event (pid=0) |
| bio_map entry leak (bio_endio not observed) | User-space periodic cleanup of timed-out entries |
| BPF verifier rejection | Compile-time error; reduce pointer chasing depth |
| ring buffer overflow | Discard events, print warning count |
| bio_endio for non-data bio (reads, metadata) | bio_map lookup miss → return early, no side effects |
| bio split | Recursive submit_bio triggers kprobe, each handled independently |
| mmap writes | MVP: no mark_buffer_dirty hook → degraded event |

## Project Structure

```
fs-observer/
├── src/
│   ├── main.c
│   ├── bpf_loader.c
│   ├── event_handler.c
│   ├── path_resolver.c
│   ├── stream_output.c
│   ├── histogram.c
│   └── html_report.c
├── bpf/
│   ├── fs_observer.bpf.c    # eBPF programs
│   └── fs_observer.h        # shared data structures
├── include/
│   └── fs_observer.h        # user-side common header
├── docs/plans/
│   └── 2026-04-15-async-write-latency-design.md
└── Makefile
```

## Build Process

```makefile
# 1. Generate vmlinux.h from target kernel BTF
bpftool btf dump file /sys/kernel/btf/vmlinux format c > bpf/vmlinux.h

# 2. Compile eBPF programs
clang -g -O2 -target bpf -c bpf/fs_observer.bpf.c -o fs_observer.bpf.o

# 3. Generate libbpf skeleton
bpftool gen skeleton fs_observer.bpf.o > src/fs_observer.skel.h

# 4. Compile user-space
gcc -o fs-observer src/*.c -lbpf -lelf -lz
```

## Future Work (Post-MVP)

- Read path tracing (syscall → VFS → page cache miss → FS → block → disk)
- mmap I/O tracking (hook set_page_dirty)
- block_rq_issue hook for finer block-layer breakdown (queue wait vs device execution)
- Adaptive dirty_page_map sizing based on /proc/meminfo Dirty field
- Go or Rust user-space rewrite for better ergonomics
