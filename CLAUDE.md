# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build Commands

| Target | What it does |
|--------|-------------|
| `make` (or `make all`) | Compile user-space binary `fs-observer` (assumes BPF `.o` and skeleton exist) |
| `make vmlinux` | Generate `bpf/vmlinux.h` from running kernel's BTF |
| `make fs_observer.bpf.o` | Compile eBPF bytecode with clang |
| `make skeleton` | Generate `src/fs_observer.skel.h` from `.bpf.o` via bpftool |
| `make clean` | Remove all build artifacts |
| `make test` | Unit tests + integration tests (requires sudo for integration tests) |

Full build from clean:
```bash
make clean && make vmlinux && make fs_observer.bpf.o && make skeleton && make
```

Runtime dependencies: `clang` (BPF target), `gcc`, `bpftool`, `libbpf-devel`, `elfutils-libelf-devel`, `zlib-devel`. Test dependencies: `libcmocka-devel`. **Root privileges required to run** (eBPF kprobes need CAP_BPF / root).

## CLI Usage

```bash
sudo ./fs-observer                           # Stream mode (default)
sudo ./fs-observer -p 1234                   # Filter by PID
sudo ./fs-observer -o histogram              # Latency histogram (Ctrl+C to display)
sudo ./fs-observer -o html -f report.html    # HTML waterfall report
sudo ./fs-observer -m 524288                 # Custom dirty_page_map size
sudo ./fs-observer -d 8:0                    # Filter by device (major:minor)
```

Options: `-p PID` (0=all), `-d major:minor` (e.g. `8:0` for sda), `-m SIZE` (default 262144), `-o stream|histogram|html`, `-f FILE` (default `report.html`), `-h` help.

## Testing

```bash
make test              # Unit tests + integration tests (requires sudo)
cd tests && make check # Unit tests only (no root needed)
sudo ./tests/integration_test.sh  # Integration tests only

# Run a single unit test binary
cd tests && make && ./test_histogram
cd tests && make && ./test_html_report
```

### Unit Tests (cmocka)

`tests/` 目录包含 4 个测试二进制，覆盖用户态组件：

| 测试文件 | 被测模块 | 用例数 |
|----------|----------|--------|
| `test_histogram.c` | `src/histogram.c` | 6 |
| `test_stream_output.c` | `src/stream_output.c` | 5 |
| `test_path_resolver.c` | `src/path_resolver.c` | 4 |
| `test_html_report.c` | `src/html_report.c` | 5 |

编译规则在 `tests/Makefile`，每个测试文件与对应源文件链接，不需要 BPF 或 root 权限。

### Integration Tests

`tests/integration_test.sh` 需要权限，验证 6 个端到端场景：stream/histogram/HTML 模式输出、PID 过滤、小 map 运行、BPF 程序清理。

### 不测试的部分

- eBPF 内核态程序（无单元测试框架，由集成测试覆盖）
- `event_handler`（依赖真实 BPF ring buffer，由集成测试覆盖）
- `bpf_loader`（依赖真实内核 BPF，由集成测试覆盖）

## Architecture

This is an eBPF-based async write I/O latency tracer. Two sides with different compilers:

**Kernel-side** (`bpf/fs_observer.bpf.c`): compiled with `clang -target bpf`, uses BPF CO-RE. Three kprobe hooks connected by BPF maps:

1. `__folio_mark_dirty` — records {pid, dirty_ts, ino, dev} keyed by folio pointer into `dirty_page_map` (LRU_HASH)
2. `submit_bio` — looks up folio pointer via `bio_vec[0].bv_page` in `dirty_page_map`, stores result keyed by bio pointer in `bio_map` (HASH)
3. `bio_endio` — looks up bio pointer in `bio_map`, emits latency event to `events` ringbuf

**User-side** (`src/*.c`): compiled with `gcc`, links against `libbpf`. Loads BPF program via auto-generated skeleton (`fs_observer.skel.h`), consumes events from ring buffer (polling loop in `main.c`), outputs in one of three modes:

| `-o` flag | Module | Output |
|-----------|--------|--------|
| `stream` (default) | `stream_output.c` | Real-time table rows to stdout |
| `histogram` | `histogram.c` | log2 latency bucket distribution, printed on SIGINT |
| `html` | `html_report.c` | Jaeger-style waterfall HTML, written on SIGINT |

**Program lifecycle**: `main.c` loads BPF, creates an event handler + path resolver, then enters a polling loop. On SIGINT/SIGTERM: histogram mode prints the distribution to stdout; HTML mode writes the waterfall report to disk; stream mode just exits. The signal handler sets an `exiting` flag; the loop drains cleanly.

**Shared structs** defined in `bpf/fs_observer.h` (kernel types `__u32`/`__u64`) and `include/fs_observer.h` (user types `uint32_t`/`uint64_t`). The two files define the same three structs (`dirty_ctx`, `bio_ctx`, `event`) and the same `enum config_key` — any change to one **must** be mirrored in the other, or events will be scrambled at runtime.

**config_map** (BPF_MAP_TYPE_ARRAY) carries runtime configuration from user-space to kernel hooks: `CFG_TARGET_PID` (0=all), `CFG_TARGET_DEV` (encoded as `(maj<<20)\|min`), `CFG_DIRTY_MAP_SIZE`.

## Key Design Decisions

- **`__folio_mark_dirty` not `mark_buffer_dirty`**: Modern kernels (5.x+) use folio instead of buffer_head. The original `mark_buffer_dirty` hook produced zero events on this kernel (RHEL 9, 5.14). Verify hook points via `/sys/kernel/debug/tracing/available_filter_functions`.

- **`bio_endio` not `block_rq_complete`**: Block layer merges multiple bios into one request. `block_rq_complete` only reports the merged request's starting sector, orphaning other bios in the map. `bio_endio` fires per-bio regardless of merging.

- **Folio/page pointer equivalence**: For order-0 folios (4KB, the common case), `folio == page` pointer. The correlation chain `dirty_page_map[folio_ptr] → bio_vec[0].bv_page` works because of this.

- **Degraded events**: When `dirty_page_map` LRU evicts entries before writeback, events arrive with `pid=0, dirty_ts=0`. Block layer latency is still valid; only page cache residency attribution is lost.

## Generated Files (gitignored)

- `bpf/vmlinux.h` — kernel BTF types, regenerated per target kernel via `make vmlinux`
- `fs_observer.bpf.o` — compiled BPF bytecode
- `src/fs_observer.skel.h` — libbpf skeleton, regenerated when BPF source changes

Any change to `bpf/fs_observer.bpf.c` or `bpf/fs_observer.h` requires re-running the full build chain.

## Extending with New Hooks

When adding new eBPF hooks, check the target kernel first:
```bash
cat /sys/kernel/debug/tracing/available_filter_functions | grep your_function
```
Kernel data structure field names change between versions. Inspect `bpf/vmlinux.h` for actual struct layouts. Use `BPF_CORE_READ()` and `BPF_CORE_READ_INTO()` for all pointer chasing — never direct dereference.

Full project documentation: `docs/project-overview.md`. Design rationale and implementation plans: `docs/plans/`.
