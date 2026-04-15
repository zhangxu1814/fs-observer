#include "stream_output.h"

#include <stdio.h>
#include <stdint.h>
#include <sys/types.h>

static const char *fmt_dev(uint32_t dev, char *buf, size_t sz)
{
    snprintf(buf, sz, "%u:%u", dev >> 20, dev & ((1 << 20) - 1));
    return buf;
}

void stream_print_header(FILE *fp)
{
    fprintf(fp,
            "%-8s %-10s %-20s %-12s %-12s %-12s %-10s %s\n",
            "PID", "DEV", "FILE", "CACHE_US", "BLK_US", "TOTAL_US",
            "BYTES", "ERR");
}

void stream_print_event(FILE *fp, const struct event *e, const char *path)
{
    char devbuf[32];
    const char *file = path ? path : "<unknown>";

    fmt_dev(e->dev, devbuf, sizeof(devbuf));

    if (e->dirty_ts == 0) {
        /* Degraded event: no dirty timestamp */
        uint64_t blk_us = (e->complete_ts - e->submit_ts) / 1000;
        fprintf(fp,
                "%-8u %-10s %-20s %-12s %-12llu %-12s %-10u %d\n",
                e->pid, devbuf, file,
                "-",          /* CACHE_US */
                (unsigned long long)blk_us,
                "-",          /* TOTAL_US */
                e->bytes, e->error);
        fprintf(fp, "  [degraded]\n");
    } else {
        uint64_t cache_us = (e->submit_ts - e->dirty_ts) / 1000;
        uint64_t blk_us   = (e->complete_ts - e->submit_ts) / 1000;
        uint64_t total_us = (e->complete_ts - e->dirty_ts) / 1000;

        fprintf(fp,
                "%-8u %-10s %-20s %-12llu %-12llu %-12llu %-10u %d\n",
                e->pid, devbuf, file,
                (unsigned long long)cache_us,
                (unsigned long long)blk_us,
                (unsigned long long)total_us,
                e->bytes, e->error);
    }
}
