#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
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
    assert_true(h.total[11] == 1);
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
