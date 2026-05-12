# Testing Infrastructure Design

## Goal

Add comprehensive testing for fs-observer: cmocka-based unit tests for user-space components, and shell-script integration tests for end-to-end verification.

## Architecture

### Unit Tests (cmocka)

**Directory:** `tests/`

**Test files and coverage:**

| File | Component | Test Cases |
|------|-----------|------------|
| `test_histogram.c` | `src/histogram.c` | Normal event recording, degraded event (dirty_ts=0), empty histogram, boundary values (0ns, max ns), multiple events accumulate correctly |
| `test_stream_output.c` | `src/stream_output.c` | Header output format, normal event formatting with latency values, degraded event shows "-" and `[degraded]`, zero-bytes event |
| `test_path_resolver.c` | `src/path_resolver.c` | Create/destroy, scan invalid PID returns gracefully, lookup non-existent ino returns NULL, scan valid PID then lookup succeeds |
| `test_html_report.c` | `src/html_report.c` | Init empty, record events, record until full returns -1, generated file contains embedded JSON, degraded events have correct styling |

**cmocka test style:**
```c
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include "histogram.h"
#include "fs_observer.h"

static void test_histogram_normal_event(void **state) {
    struct histogram h;
    histogram_init(&h);
    struct event e = { .dirty_ts = 1000, .submit_ts = 2000, .complete_ts = 3000 };
    histogram_record(&h, &e);
    assert_int_equal(h.count, 1);
}
```

**Build:** `tests/Makefile` compiles each test file against the corresponding source file with cmocka.

### Integration Tests

**File:** `tests/integration_test.sh`

Test scenarios:
1. **Basic write detection**: dd write + sync → verify at least 1 event captured
2. **Stream mode**: verify output has header line and data lines with numeric fields
3. **Histogram mode**: verify output contains "page_cache_residency" and "block_layer_latency" sections
4. **HTML mode**: verify HTML file generated, contains embedded event JSON
5. **PID filter**: run with `-p <pid>` → verify all events have that PID
6. **Degraded events**: run with `-m 16` (tiny map) → verify `[degraded]` appears
7. **Cleanup**: verify no residual BPF programs after exit

Verification method: capture fs-observer output, grep for expected patterns.

### Build Integration

Top-level Makefile gets a `test` target:
```makefile
test:
	cd tests && $(MAKE)
	./tests/run_tests.sh
```

## Tech Stack

- cmocka (C unit testing framework)
- bash (integration test scripts)
- dd / fio (I/O workload generators)
- grep / awk (output verification)

## Not Tested

- eBPF kernel-side programs (no unit testing framework for BPF; verified via integration tests)
- event_handler (depends on real BPF ring buffer; verified via integration tests)
- bpf_loader (depends on real kernel BPF; verified via integration tests)
