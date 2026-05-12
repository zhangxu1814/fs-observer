#include "histogram.h"

#include <stdio.h>
#include <stdint.h>
#include <strings.h>

static int log2_slot(uint64_t val)
{
    if (val == 0)
        return 0;
    return 64 - __builtin_clzll(val);
}

void histogram_init(struct histogram *h)
{
    bzero(h, sizeof(*h));
}

void histogram_record(struct histogram *h, const struct event *e)
{
    h->count++;

    if (e->dirty_ts != 0) {
        uint64_t cache_ns = e->submit_ts - e->dirty_ts;
        uint64_t blk_ns   = e->complete_ts - e->submit_ts;
        uint64_t total_ns = e->complete_ts - e->dirty_ts;

        int slot;

        slot = log2_slot(cache_ns);
        if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
        h->page_cache[slot]++;

        slot = log2_slot(blk_ns);
        if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
        h->block_layer[slot]++;

        slot = log2_slot(total_ns);
        if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
        h->total[slot]++;

        if (e->issue_ts > 0 && e->issue_ts >= e->submit_ts
            && e->complete_ts >= e->issue_ts) {
            uint64_t queue_ns = e->issue_ts - e->submit_ts;
            uint64_t dev_ns   = e->complete_ts - e->issue_ts;

            slot = log2_slot(queue_ns);
            if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
            h->queue_wait[slot]++;

            slot = log2_slot(dev_ns);
            if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
            h->device_latency[slot]++;
        }
    } else {
        /* Degraded event: only block layer latency available */
        uint64_t blk_ns = e->complete_ts - e->submit_ts;

        int slot = log2_slot(blk_ns);
        if (slot >= HIST_SLOTS) slot = HIST_SLOTS - 1;
        h->block_layer[slot]++;
    }
}

static void print_hist_section(FILE *fp, const char *title,
                               const uint64_t *slots)
{
    uint64_t max_val = 0;
    int i;

    for (i = 0; i < HIST_SLOTS; i++) {
        if (slots[i] > max_val)
            max_val = slots[i];
    }

    fprintf(fp, "\n%s\n", title);
    fprintf(fp, "     nsecs           : count    distribution\n");

    for (i = 0; i < HIST_SLOTS; i++) {
        if (slots[i] == 0)
            continue;

        uint64_t lo = (i == 0) ? 0 : (1ULL << (i - 1));
        uint64_t hi = (i == 0) ? 0 : ((1ULL << i) - 1);

        int bar_width = 40;
        int bar_len = 0;
        if (max_val > 0)
            bar_len = (int)((double)slots[i] / (double)max_val * bar_width);
        if (bar_len == 0 && slots[i] > 0)
            bar_len = 1;

        fprintf(fp, "  ");

        if (i == 0) {
            fprintf(fp, "%-18s : %-8llu ", "0",
                    (unsigned long long)slots[i]);
        } else if (i <= 9) {
            /* Values fit in reasonable range */
            fprintf(fp, "%5llu -> %-9llu : %-8llu ",
                    (unsigned long long)lo,
                    (unsigned long long)hi,
                    (unsigned long long)slots[i]);
        } else {
            /* Large powers of 2 */
            fprintf(fp, "%5llu -> %-9llu : %-8llu ",
                    (unsigned long long)lo,
                    (unsigned long long)hi,
                    (unsigned long long)slots[i]);
        }

        /* Print bar */
        fputc('|', fp);
        int j;
        for (j = 0; j < bar_len; j++)
            fputc('*', fp);
        for (; j < bar_width; j++)
            fputc(' ', fp);
        fprintf(fp, "|    |\n");
    }
}

void histogram_print(const struct histogram *h, FILE *fp)
{
    fprintf(fp, "\nHistogram: %llu events recorded\n",
            (unsigned long long)h->count);

    print_hist_section(fp, "page_cache_residency", h->page_cache);
    print_hist_section(fp, "block_layer_latency", h->block_layer);
    print_hist_section(fp, "total_e2e", h->total);
    print_hist_section(fp, "queue_wait", h->queue_wait);
    print_hist_section(fp, "device_latency", h->device_latency);
}
