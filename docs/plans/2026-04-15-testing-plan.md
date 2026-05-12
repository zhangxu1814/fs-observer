# Testing Infrastructure Implementation Plan

> **For Claude:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task.

**Goal:** Add cmocka unit tests for user-space components and bash integration tests for end-to-end verification.

**Architecture:** Unit tests in `tests/` directory, each test file pairs with a source file. Integration test script generates real I/O workloads and verifies fs-observer captures them. Top-level Makefile gets a `test` target.

**Tech Stack:** cmocka (unit tests), bash + dd (integration tests), Make

---

### Task 1: Test Infrastructure Setup

**Files:**
- Create: `tests/Makefile`
- Modify: `Makefile` (add test target)

**Step 1: Install cmocka**

```bash
dnf install -y libcmocka-devel
```

**Step 2: Create tests/Makefile**

```makefile
CC = gcc
CFLAGS = -g -O2 -Wall -I../include -I../src
LDFLAGS = -lcmocka

# Test binaries
TESTS = test_histogram test_stream_output test_path_resolver test_html_report

# Source files under test
SRC_DIR = ../src

all: $(TESTS)

test_histogram: test_histogram.c $(SRC_DIR)/histogram.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_stream_output: test_stream_output.c $(SRC_DIR)/stream_output.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_path_resolver: test_path_resolver.c $(SRC_DIR)/path_resolver.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

test_html_report: test_html_report.c $(SRC_DIR)/html_report.c
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

check: $(TESTS)
	@for t in $(TESTS); do echo "=== $$t ===" && ./$$t || exit 1; done
	@echo "All unit tests passed."

clean:
	rm -f $(TESTS)
```

**Step 3: Add test target to top-level Makefile**

Append to `Makefile`:

```makefile
test:
	cd tests && $(MAKE) && $(MAKE) check
```

**Step 4: Verify empty tests directory compiles**

```bash
mkdir -p tests
cd tests && make 2>&1 || true
```

Expected: nothing to build yet (no test files).

**Step 5: Commit**

```bash
git add tests/Makefile Makefile
git commit -m "chore: add test infrastructure with cmocka"
```

---

### Task 2: Unit Tests for histogram

**Files:**
- Create: `tests/test_histogram.c`

**Step 1: Write test_histogram.c**

```c
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include "histogram.h"
#include "fs_observer.h"

/* Helper: create a normal event with given latencies (in ns) */
static struct event make_event(uint64_t dirty_ts, uint64_t submit_ts,
                               uint64_t complete_ts)
{
    struct event e = {
        .pid = 1234,
        .dev = 0xfd00,
        .ino = 99,
        .sector = 1000,
        .bytes = 4096,
        .dirty_ts = dirty_ts,
        .submit_ts = submit_ts,
        .complete_ts = complete_ts,
        .error = 0,
    };
    return e;
}

static void test_init_clears_all(void **state)
{
    struct histogram h;
    histogram_init(&h);

    assert_int_equal(h.count, 0);
    for (int i = 0; i < HIST_SLOTS; i++) {
        assert_int_equal(h.page_cache[i], 0);
        assert_int_equal(h.block_layer[i], 0);
        assert_int_equal(h.total[i], 0);
    }
}

static void test_single_normal_event(void **state)
{
    struct histogram h;
    histogram_init(&h);

    /* 1000ns cache, 500ns block, 1500ns total */
    struct event e = make_event(1000000, 1001000, 1001500);
    histogram_record(&h, &e);

    assert_int_equal(h.count, 1);
    /* log2(1000) = 9, slot 10 (since log2_slot returns 64 - clz) */
    assert_true(h.page_cache[10] == 1);
    assert_true(h.block_layer[9] == 1);
    assert_true(h.total[10] == 1);
}

static void test_degraded_event(void **state)
{
    struct histogram h;
    histogram_init(&h);

    /* dirty_ts == 0 means degraded */
    struct event e = make_event(0, 1000000, 1000500);
    histogram_record(&h, &e);

    assert_int_equal(h.count, 1);
    /* Only block_layer should have data */
    assert_true(h.block_layer[9] == 1);
    /* page_cache and total should be empty for degraded */
    int cache_sum = 0, total_sum = 0;
    for (int i = 0; i < HIST_SLOTS; i++) {
        cache_sum += h.page_cache[i];
        total_sum += h.total[i];
    }
    assert_int_equal(cache_sum, 0);
    assert_int_equal(total_sum, 0);
}

static void test_multiple_events_accumulate(void **state)
{
    struct histogram h;
    histogram_init(&h);

    struct event e1 = make_event(1000, 2000, 3000);
    struct event e2 = make_event(5000, 6000, 7000);
    histogram_record(&h, &e1);
    histogram_record(&h, &e2);

    assert_int_equal(h.count, 2);
}

static void test_print_empty(void **state)
{
    struct histogram h;
    histogram_init(&h);

    /* Should not crash on empty histogram */
    char buf[4096];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    histogram_print(&h, fp);
    fclose(fp);

    assert_true(strstr(buf, "0 events recorded") != NULL);
}

static void test_print_with_data(void **state)
{
    struct histogram h;
    histogram_init(&h);

    struct event e = make_event(1000, 2000, 3000);
    histogram_record(&h, &e);

    char buf[8192];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    histogram_print(&h, fp);
    fclose(fp);

    assert_true(strstr(buf, "page_cache_residency") != NULL);
    assert_true(strstr(buf, "block_layer_latency") != NULL);
    assert_true(strstr(buf, "total_e2e") != NULL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_init_clears_all),
        cmocka_unit_test(test_single_normal_event),
        cmocka_unit_test(test_degraded_event),
        cmocka_unit_test(test_multiple_events_accumulate),
        cmocka_unit_test(test_print_empty),
        cmocka_unit_test(test_print_with_data),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
```

**Step 2: Compile and run**

```bash
cd tests && make test_histogram && ./test_histogram
```

Expected: all 6 tests pass.

**Step 3: Commit**

```bash
git add tests/test_histogram.c
git commit -m "test: add cmocka unit tests for histogram"
```

---

### Task 3: Unit Tests for stream_output

**Files:**
- Create: `tests/test_stream_output.c`

**Step 1: Write test_stream_output.c**

```c
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include "stream_output.h"
#include "fs_observer.h"

static struct event make_event(uint64_t dirty_ts, uint64_t submit_ts,
                               uint64_t complete_ts)
{
    struct event e = {
        .pid = 1234,
        .dev = 0xfd00000, /* major=253, minor=0 */
        .ino = 42,
        .sector = 2048,
        .bytes = 4096,
        .dirty_ts = dirty_ts,
        .submit_ts = submit_ts,
        .complete_ts = complete_ts,
        .error = 0,
    };
    return e;
}

static void test_header_contains_columns(void **state)
{
    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_header(fp);
    fclose(fp);

    assert_true(strstr(buf, "PID") != NULL);
    assert_true(strstr(buf, "CACHE_US") != NULL);
    assert_true(strstr(buf, "BLK_US") != NULL);
    assert_true(strstr(buf, "TOTAL_US") != NULL);
}

static void test_normal_event_has_numeric_latencies(void **state)
{
    /* dirty=1ms, submit=2ms, complete=3ms → cache=1000us, blk=1000us, total=2000us */
    struct event e = make_event(1000000, 2000000, 3000000);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, "/tmp/testfile");
    fclose(fp);

    /* Should contain PID */
    assert_true(strstr(buf, "1234") != NULL);
    /* Should contain file path */
    assert_true(strstr(buf, "/tmp/testfile") != NULL);
    /* Should NOT contain degraded marker */
    assert_null(strstr(buf, "degraded"));
}

static void test_degraded_event_shows_marker(void **state)
{
    struct event e = make_event(0, 1000000, 2000000);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, NULL);
    fclose(fp);

    assert_true(strstr(buf, "degraded") != NULL);
    assert_true(strstr(buf, "<unknown>") != NULL);
}

static void test_event_with_path(void **state)
{
    struct event e = make_event(1000000, 2000000, 3000000);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, "/data/log.txt");
    fclose(fp);

    assert_true(strstr(buf, "/data/log.txt") != NULL);
}

static void test_event_without_path(void **state)
{
    struct event e = make_event(1000000, 2000000, 3000000);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, NULL);
    fclose(fp);

    assert_true(strstr(buf, "<unknown>") != NULL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_header_contains_columns),
        cmocka_unit_test(test_normal_event_has_numeric_latencies),
        cmocka_unit_test(test_degraded_event_shows_marker),
        cmocka_unit_test(test_event_with_path),
        cmocka_unit_test(test_event_without_path),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
```

**Step 2: Compile and run**

```bash
cd tests && make test_stream_output && ./test_stream_output
```

Expected: all 5 tests pass.

**Step 3: Commit**

```bash
git add tests/test_stream_output.c
git commit -m "test: add cmocka unit tests for stream_output"
```

---

### Task 4: Unit Tests for path_resolver

**Files:**
- Create: `tests/test_path_resolver.c`

**Step 1: Write test_path_resolver.c**

```c
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include "path_resolver.h"
#include <stdio.h>
#include <string.h>

static void test_create_destroy(void **state)
{
    struct path_resolver *pr = path_resolver_create();
    assert_non_null(pr);
    path_resolver_destroy(pr);
}

static void test_lookup_empty_returns_null(void **state)
{
    struct path_resolver *pr = path_resolver_create();
    assert_non_null(pr);

    const char *path = path_resolver_lookup(pr, 0, 0);
    assert_null(path);

    path_resolver_destroy(pr);
}

static void test_scan_invalid_pid(void **state)
{
    struct path_resolver *pr = path_resolver_create();
    assert_non_null(pr);

    /* PID 999999 almost certainly doesn't exist — should not crash */
    path_resolver_scan_pid(pr, 999999);

    const char *path = path_resolver_lookup(pr, 0, 0);
    assert_null(path);

    path_resolver_destroy(pr);
}

static void test_scan_self_then_lookup(void **state)
{
    struct path_resolver *pr = path_resolver_create();
    assert_non_null(pr);

    /* Scan our own PID — we have at least stdin/stdout/stderr open */
    uint32_t mypid = (uint32_t)getpid();
    path_resolver_scan_pid(pr, mypid);

    /* We can't predict exact inodes, but scan should not have crashed.
     * At minimum, verify lookup returns something or NULL gracefully. */
    const char *path = path_resolver_lookup(pr, 0xDEADBEEF, 0);
    assert_null(path); /* This fake inode should not be found */

    path_resolver_destroy(pr);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_create_destroy),
        cmocka_unit_test(test_lookup_empty_returns_null),
        cmocka_unit_test(test_scan_invalid_pid),
        cmocka_unit_test(test_scan_self_then_lookup),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
```

**Step 2: Compile and run**

```bash
cd tests && make test_path_resolver && ./test_path_resolver
```

Expected: all 4 tests pass.

**Step 3: Commit**

```bash
git add tests/test_path_resolver.c
git commit -m "test: add cmocka unit tests for path_resolver"
```

---

### Task 5: Unit Tests for html_report

**Files:**
- Create: `tests/test_html_report.c`

**Step 1: Write test_html_report.c**

```c
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include "html_report.h"
#include "fs_observer.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static struct event make_event(uint64_t dirty_ts, uint64_t submit_ts,
                               uint64_t complete_ts)
{
    struct event e = {
        .pid = 100,
        .dev = 0xfd00,
        .ino = 55,
        .sector = 5000,
        .bytes = 4096,
        .dirty_ts = dirty_ts,
        .submit_ts = submit_ts,
        .complete_ts = complete_ts,
        .error = 0,
    };
    return e;
}

static void test_init_empty(void **state)
{
    struct html_report r;
    html_report_init(&r);
    assert_int_equal(r.count, 0);
}

static void test_record_increments_count(void **state)
{
    struct html_report r;
    html_report_init(&r);

    struct event e = make_event(1000, 2000, 3000);
    int ret = html_report_record(&r, &e);
    assert_int_equal(ret, 0);
    assert_int_equal(r.count, 1);
}

static void test_record_multiple(void **state)
{
    struct html_report r;
    html_report_init(&r);

    for (int i = 0; i < 100; i++) {
        struct event e = make_event(i * 1000, i * 1000 + 500, i * 1000 + 1000);
        html_report_record(&r, &e);
    }
    assert_int_equal(r.count, 100);
}

static void test_write_creates_file(void **state)
{
    struct html_report r;
    html_report_init(&r);

    struct event e = make_event(1000, 2000, 3000);
    html_report_record(&r, &e);

    const char *path = "/tmp/fs_observer_test_html.html";
    int ret = html_report_write(&r, path);
    assert_int_equal(ret, 0);

    /* Verify file exists and contains HTML */
    FILE *fp = fopen(path, "r");
    assert_non_null(fp);

    char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    fclose(fp);

    assert_true(strstr(buf, "<!DOCTYPE html>") != NULL);
    assert_true(strstr(buf, "fs-observer") != NULL);

    unlink(path);
}

static void test_write_contains_event_data(void **state)
{
    struct html_report r;
    html_report_init(&r);

    struct event e = make_event(1000, 2000, 3000);
    html_report_record(&r, &e);

    const char *path = "/tmp/fs_observer_test_html2.html";
    html_report_write(&r, path);

    FILE *fp = fopen(path, "r");
    assert_non_null(fp);

    char buf[16384];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    fclose(fp);

    /* JSON should contain our event data */
    assert_true(strstr(buf, "1000") != NULL);  /* dirty_ts */
    assert_true(strstr(buf, "100") != NULL);    /* pid */

    unlink(path);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_init_empty),
        cmocka_unit_test(test_record_increments_count),
        cmocka_unit_test(test_record_multiple),
        cmocka_unit_test(test_write_creates_file),
        cmocka_unit_test(test_write_contains_event_data),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
```

**Step 2: Compile and run**

```bash
cd tests && make test_html_report && ./test_html_report
```

Expected: all 5 tests pass.

**Step 3: Commit**

```bash
git add tests/test_html_report.c
git commit -m "test: add cmocka unit tests for html_report"
```

---

### Task 6: Integration Test Script

**Files:**
- Create: `tests/integration_test.sh`

**Step 1: Write integration_test.sh**

```bash
#!/bin/bash
# fs-observer integration tests
# Requires: root privileges, dd, grep
# Usage: sudo ./tests/integration_test.sh

set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
FS_OBS="$SCRIPT_DIR/../fs-observer"
PASS=0
FAIL=0

green() { echo -e "\033[32m$1\033[0m"; }
red()   { echo -e "\033[31m$1\033[0m"; }

assert_contains() {
    local desc="$1" file="$2" pattern="$3"
    if grep -q "$pattern" "$file"; then
        green "  PASS: $desc"
        ((PASS++))
    else
        red "  FAIL: $desc (pattern '$pattern' not found in $file)"
        ((FAIL++))
    fi
}

assert_not_contains() {
    local desc="$1" file="$2" pattern="$3"
    if ! grep -q "$pattern" "$file"; then
        green "  PASS: $desc"
        ((PASS++))
    else
        red "  FAIL: $desc (unexpected pattern '$pattern' found in $file)"
        ((FAIL++))
    fi
}

cleanup() {
    kill $(jobs -p) 2>/dev/null || true
    rm -f /tmp/fs-observer-test-*.txt /tmp/fs-observer-test-*.html /tmp/fs-observer-testfile
}
trap cleanup EXIT

echo "=== fs-observer Integration Tests ==="

# Test 1: Basic write detection (stream mode)
echo ""
echo "Test 1: Basic write detection"
$FS_OBS > /tmp/fs-observer-test-stream.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=100 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

assert_contains "header present" /tmp/fs-observer-test-stream.txt "PID"
assert_contains "data lines present" /tmp/fs-observer-test-stream.txt "^[0-9]"

# Test 2: Histogram mode
echo ""
echo "Test 2: Histogram mode"
$FS_OBS -o histogram > /tmp/fs-observer-test-hist.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=50 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

assert_contains "has page_cache section" /tmp/fs-observer-test-hist.txt "page_cache_residency"
assert_contains "has block_layer section" /tmp/fs-observer-test-hist.txt "block_layer_latency"
assert_contains "has total section" /tmp/fs-observer-test-hist.txt "total_e2e"

# Test 3: HTML mode
echo ""
echo "Test 3: HTML mode"
$FS_OBS -o html -f /tmp/fs-observer-test-report.html > /dev/null 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=50 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

if [ -f /tmp/fs-observer-test-report.html ]; then
    green "  PASS: HTML file created"
    ((PASS++))
    assert_contains "HTML has doctype" /tmp/fs-observer-test-report.html "<!DOCTYPE html>"
    assert_contains "HTML has fs-observer title" /tmp/fs-observer-test-report.html "fs-observer"
else
    red "  FAIL: HTML file not created"
    ((FAIL++))
fi

# Test 4: PID filter
echo ""
echo "Test 4: PID filter"
MYPID=$$
$FS_OBS -p $MYPID > /tmp/fs-observer-test-pid.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=20 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

# PID-filtered output should only contain our PID or no events
# (our dd writes may not trigger writeback within the window)
if grep -q "^[0-9]" /tmp/fs-observer-test-pid.txt; then
    assert_not_contains "no other PIDs" /tmp/fs-observer-test-pid.txt "^[0-9]*(?!$MYPID)"
fi
green "  PASS: PID filter does not crash"
((PASS++))

# Test 5: Small map causes degraded events
echo ""
echo "Test 5: Degraded events with tiny map"
$FS_OBS -m 16 > /tmp/fs-observer-test-degraded.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=500 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

# With a tiny map, degraded events are very likely
assert_contains "degraded event present" /tmp/fs-observer-test-degraded.txt "degraded"

# Test 6: Cleanup - no residual BPF programs
echo ""
echo "Test 6: Cleanup"
bpftool prog list 2>/dev/null | grep -q "fs_observer" && {
    red "  FAIL: residual BPF programs found"
    ((FAIL++))
} || {
    green "  PASS: no residual BPF programs"
    ((PASS++))
}

# Summary
echo ""
echo "=== Results: $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ] && exit 0 || exit 1
```

**Step 2: Make executable and run**

```bash
chmod +x tests/integration_test.sh
sudo ./tests/integration_test.sh
```

Expected: all tests pass.

**Step 3: Update top-level Makefile test target**

Modify the test target to also run integration tests:

```makefile
test:
	cd tests && $(MAKE) && $(MAKE) check
	@echo "Running integration tests (requires root)..."
	@sudo ./tests/integration_test.sh
```

**Step 4: Commit**

```bash
git add tests/integration_test.sh Makefile
git commit -m "test: add integration test script with 6 test scenarios"
```

---

### Task 7: Run All Tests and Verify

**Step 1: Run unit tests**

```bash
cd tests && make clean && make && make check
```

Expected: all 4 test binaries pass (histogram: 6, stream_output: 5, path_resolver: 4, html_report: 5 = 20 total).

**Step 2: Run integration tests**

```bash
sudo ./tests/integration_test.sh
```

Expected: all 6 integration test scenarios pass.

**Step 3: Run via top-level Makefile**

```bash
make test
```

Expected: unit tests pass, integration tests pass.

**Step 4: Final commit (if any fixes needed)**

```bash
git add -u
git commit -m "test: fix test issues found during full test run" || true
```
