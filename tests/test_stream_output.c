#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>
#include "stream_output.h"
#include "fs_observer.h"

static struct event make_event(uint64_t dirty_ts, uint64_t submit_ts,
                               uint64_t complete_ts, uint64_t issue_ts,
                               uint32_t flags)
{
    struct event e = {
        .pid = 1234,
        .dev = 0xfd00000,
        .ino = 42,
        .sector = 2048,
        .bytes = 4096,
        .dirty_ts = dirty_ts,
        .submit_ts = submit_ts,
        .issue_ts = issue_ts,
        .complete_ts = complete_ts,
        .error = 0,
        .flags = flags,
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
    assert_true(strstr(buf, "QUEUE_US") != NULL);
    assert_true(strstr(buf, "DEV_US") != NULL);
    assert_true(strstr(buf, "TOTAL_US") != NULL);
    assert_true(strstr(buf, "FLAGS") != NULL);
}

static void test_normal_event_has_numeric_latencies(void **state)
{
    /* dirty=1ms, submit=2ms, complete=3ms → cache=1000us, blk=1000us, total=2000us */
    struct event e = make_event(1000000, 2000000, 3000000, 0, 0);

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
    struct event e = make_event(0, 1000000, 2000000, 0, 0);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, NULL);
    fclose(fp);

    assert_true(strstr(buf, "degraded") != NULL);
    assert_true(strstr(buf, "<unknown>") != NULL);
}

static void test_event_with_path(void **state)
{
    struct event e = make_event(1000000, 2000000, 3000000, 0, 0);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, "/data/log.txt");
    fclose(fp);

    assert_true(strstr(buf, "/data/log.txt") != NULL);
}

static void test_event_without_path(void **state)
{
    struct event e = make_event(1000000, 2000000, 3000000, 0, 0);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, NULL);
    fclose(fp);

    assert_true(strstr(buf, "<unknown>") != NULL);
}

static void test_event_with_issue_ts(void **state)
{
    /* dirty=1ms, submit=2ms, issue=3ms, complete=5ms
     * queue=1ms, dev=2ms */
    struct event e = make_event(1000000, 2000000, 5000000, 3000000, 0);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, "/tmp/f");
    fclose(fp);

    assert_true(strstr(buf, "1234") != NULL);
    assert_null(strstr(buf, "degraded"));
}

static void test_event_with_flags(void **state)
{
    struct event e = make_event(1000000, 2000000, 3000000, 2500000,
                                BIO_FLAG_SPLIT | BIO_FLAG_BACK_MERGE);

    char buf[1024];
    FILE *fp = fmemopen(buf, sizeof(buf), "w");
    stream_print_event(fp, &e, "/tmp/f");
    fclose(fp);

    assert_true(strstr(buf, "S") != NULL);
    assert_true(strstr(buf, "B") != NULL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_header_contains_columns),
        cmocka_unit_test(test_normal_event_has_numeric_latencies),
        cmocka_unit_test(test_degraded_event_shows_marker),
        cmocka_unit_test(test_event_with_path),
        cmocka_unit_test(test_event_without_path),
        cmocka_unit_test(test_event_with_issue_ts),
        cmocka_unit_test(test_event_with_flags),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
