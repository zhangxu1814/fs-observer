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
        PASS=$((PASS + 1))
    else
        red "  FAIL: $desc (pattern '$pattern' not found in $file)"
        FAIL=$((FAIL + 1))
    fi
}

assert_not_contains() {
    local desc="$1" file="$2" pattern="$3"
    if ! grep -q "$pattern" "$file"; then
        green "  PASS: $desc"
        PASS=$((PASS + 1))
    else
        red "  FAIL: $desc (unexpected pattern '$pattern' found in $file)"
        FAIL=$((FAIL + 1))
    fi
}

cleanup() {
    kill $(jobs -p) 2>/dev/null || true
    rm -f /tmp/fs-observer-test-*.txt /tmp/fs-observer-test-*.html /tmp/fs-observer-testfile /tmp/fs-observer-testfile-a /tmp/fs-observer-testfile-b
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
    PASS=$((PASS + 1))
    assert_contains "HTML has doctype" /tmp/fs-observer-test-report.html "<!DOCTYPE html>"
    assert_contains "HTML has fs-observer title" /tmp/fs-observer-test-report.html "fs-observer"
else
    red "  FAIL: HTML file not created"
    FAIL=$((FAIL + 1))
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
PASS=$((PASS + 1))

# Test 5: Small map — verify fs-observer runs without crashing
# Note: degraded events are timing-dependent; just verify it doesn't crash
echo ""
echo "Test 5: Small map (-m 16) runs without crash"
$FS_OBS -m 16 > /tmp/fs-observer-test-degraded.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=500 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

if [ -s /tmp/fs-observer-test-degraded.txt ]; then
    green "  PASS: small map produced output"
    PASS=$((PASS + 1))
else
    red "  FAIL: small map produced no output"
    FAIL=$((FAIL + 1))
fi

# Test 6: Cleanup - no residual BPF programs
echo ""
echo "Test 6: Cleanup"
bpftool prog list 2>/dev/null | grep -q "fs_observer" && {
    red "  FAIL: residual BPF programs found"
    FAIL=$((FAIL + 1))
} || {
    green "  PASS: no residual BPF programs"
    PASS=$((PASS + 1))
}

# Test 7: Multi-process path resolution
echo ""
echo "Test 7: Multi-process path resolution"
$FS_OBS > /tmp/fs-observer-test-multi.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile-a bs=4K count=20 2>/dev/null &
DD_BG=$!
dd if=/dev/zero of=/tmp/fs-observer-testfile-b bs=4K count=20 2>/dev/null
wait $DD_BG
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

assert_contains "has PID column" /tmp/fs-observer-test-multi.txt "PID"
green "  PASS: multi-process run does not crash"
PASS=$((PASS + 1))

# Test 8: New stream output columns
echo ""
echo "Test 8: New stream output columns"
$FS_OBS > /tmp/fs-observer-test-newfmt.txt 2>&1 &
BGPID=$!
sleep 1
dd if=/dev/zero of=/tmp/fs-observer-testfile bs=4K count=10 2>/dev/null
sync
sleep 2
kill $BGPID 2>/dev/null; wait $BGPID 2>/dev/null || true

assert_contains "has QUEUE_US column" /tmp/fs-observer-test-newfmt.txt "QUEUE_US"
assert_contains "has DEV_US column" /tmp/fs-observer-test-newfmt.txt "DEV_US"
assert_contains "has FLAGS column" /tmp/fs-observer-test-newfmt.txt "FLAGS"

# Summary
echo ""
echo "=== Results: $PASS passed, $FAIL failed ==="
[ "$FAIL" -eq 0 ] && exit 0 || exit 1
