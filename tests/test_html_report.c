#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>
#include "html_report.h"
#include "fs_observer.h"
#include <stdio.h>
#include <unistd.h>

static struct event make_event(uint64_t dirty_ts, uint64_t submit_ts,
                               uint64_t complete_ts, uint64_t issue_ts)
{
    struct event e = {
        .pid = 100,
        .dev = 0xfd00,
        .ino = 55,
        .sector = 5000,
        .bytes = 4096,
        .dirty_ts = dirty_ts,
        .submit_ts = submit_ts,
        .issue_ts = issue_ts,
        .complete_ts = complete_ts,
        .error = 0,
        .flags = 0,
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

    struct event e = make_event(1000, 2000, 3000, 0);
    int ret = html_report_record(&r, &e);
    assert_int_equal(ret, 0);
    assert_int_equal(r.count, 1);
}

static void test_record_multiple(void **state)
{
    struct html_report r;
    html_report_init(&r);

    for (int i = 0; i < 100; i++) {
        struct event e = make_event(i * 1000, i * 1000 + 500, i * 1000 + 1000, 0);
        html_report_record(&r, &e);
    }
    assert_int_equal(r.count, 100);
}

static void test_write_creates_file(void **state)
{
    struct html_report r;
    html_report_init(&r);

    struct event e = make_event(1000, 2000, 3000, 0);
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

    struct event e = make_event(1000, 2000, 3000, 0);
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

static void test_write_with_flags_and_issue_ts(void **state)
{
    struct html_report r;
    html_report_init(&r);

    struct event e = make_event(1000, 2000, 5000, 3000);
    e.flags = BIO_FLAG_SPLIT;
    html_report_record(&r, &e);

    const char *path = "/tmp/fs_observer_test_html_flags.html";
    html_report_write(&r, path);

    FILE *fp = fopen(path, "r");
    assert_non_null(fp);

    char buf[32768];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    buf[n] = '\0';
    fclose(fp);

    assert_true(strstr(buf, "\"flags\":1") != NULL);
    assert_true(strstr(buf, "\"issue_ts\":3000") != NULL);
    assert_true(strstr(buf, "\"queue_us\"") != NULL);
    assert_true(strstr(buf, "\"dev_us\"") != NULL);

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
        cmocka_unit_test(test_write_with_flags_and_issue_ts),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
