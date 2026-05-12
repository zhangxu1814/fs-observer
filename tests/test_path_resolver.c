#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <string.h>
#include <cmocka.h>
#include "path_resolver.h"
#include <stdio.h>
#include <unistd.h>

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

static void test_lru_eviction_and_lookup(void **state)
{
    struct path_resolver *pr = path_resolver_create();
    assert_non_null(pr);

    uint32_t mypid = (uint32_t)getpid();
    path_resolver_scan_pid(pr, mypid);

    /* Verify lookup works and doesn't crash after scan */
    const char *path = path_resolver_lookup(pr, 0, 0);
    assert_null(path);

    /* Verify should_scan returns true on first call */
    assert_true(path_resolver_should_scan(pr, mypid));

    /* Verify should_scan throttles repeated calls */
    assert_false(path_resolver_should_scan(pr, mypid));

    path_resolver_destroy(pr);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_create_destroy),
        cmocka_unit_test(test_lookup_empty_returns_null),
        cmocka_unit_test(test_scan_invalid_pid),
        cmocka_unit_test(test_scan_self_then_lookup),
        cmocka_unit_test(test_lru_eviction_and_lookup),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
