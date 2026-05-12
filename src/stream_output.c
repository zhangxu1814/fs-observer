#include "stream_output.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

static const char *fmt_dev(uint32_t dev, char *buf, size_t sz)
{
    snprintf(buf, sz, "%u:%u", dev >> 20, dev & ((1 << 20) - 1));
    return buf;
}

void stream_print_header(FILE *fp)
{
    fprintf(fp,
            "%-8s %-10s %-20s %-12s %-12s %-10s %-10s %-10s %-6s %s\n",
            "PID", "DEV", "FILE", "CACHE_US", "QUEUE_US", "DEV_US",
            "TOTAL_US", "BYTES", "FLAGS", "ERR");
}

void stream_print_event(FILE *fp, const struct event *e, const char *path)
{
    char devbuf[32];
    const char *file = path ? path : "<unknown>";

    fmt_dev(e->dev, devbuf, sizeof(devbuf));

    /* Build flags string */
    char flags_str[16] = "";
    if (e->flags & BIO_FLAG_SPLIT)
        strcat(flags_str, "S");
    if (e->flags & BIO_FLAG_BACK_MERGE)
        strcat(flags_str, flags_str[0] ? ",B" : "B");
    if (e->flags & BIO_FLAG_FRONT_MERGE)
        strcat(flags_str, flags_str[0] ? ",F" : "F");
    if (flags_str[0] == '\0')
        flags_str[0] = ' ';

    if (e->dirty_ts == 0) {
        /* Degraded event: no dirty timestamp */
        uint64_t blk_us = (e->complete_ts - e->submit_ts) / 1000;
        fprintf(fp,
                "%-8u %-10s %-20s %-12s %-12s %-10s %-10llu %-10u %-6s %d\n",
                e->pid, devbuf, file,
                "-",           /* CACHE_US */
                "-",           /* QUEUE_US */
                "-",           /* DEV_US */
                (unsigned long long)blk_us, /* TOTAL_US */
                e->bytes, flags_str, e->error);
        fprintf(fp, "  [degraded]\n");
    } else {
        uint64_t cache_us = (e->submit_ts - e->dirty_ts) / 1000;
        uint64_t total_us = (e->complete_ts - e->dirty_ts) / 1000;
        uint64_t queue_us = 0;
        uint64_t dev_us   = 0;

        if (e->issue_ts > 0 && e->issue_ts >= e->submit_ts
            && e->complete_ts >= e->issue_ts) {
            queue_us = (e->issue_ts - e->submit_ts) / 1000;
            dev_us   = (e->complete_ts - e->issue_ts) / 1000;
        } else {
            /* Fallback: block layer latency as single value in DEV_US */
            dev_us = (e->complete_ts - e->submit_ts) / 1000;
        }

        fprintf(fp,
                "%-8u %-10s %-20s %-12llu %-12llu %-10llu %-10llu %-10u %-6s %d\n",
                e->pid, devbuf, file,
                (unsigned long long)cache_us,
                (unsigned long long)queue_us,
                (unsigned long long)dev_us,
                (unsigned long long)total_us,
                e->bytes, flags_str, e->error);
    }
}
