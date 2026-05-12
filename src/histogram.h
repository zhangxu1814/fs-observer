#ifndef __HISTOGRAM_H
#define __HISTOGRAM_H

#include "fs_observer.h"
#include <stdio.h>
#include <stdint.h>

#define HIST_SLOTS 65  /* log2 slots from 0 to 2^64 */

struct histogram {
    uint64_t page_cache[HIST_SLOTS];
    uint64_t block_layer[HIST_SLOTS];
    uint64_t total[HIST_SLOTS];
    uint64_t queue_wait[HIST_SLOTS];
    uint64_t device_latency[HIST_SLOTS];
    uint64_t count;
};

void histogram_init(struct histogram *h);
void histogram_record(struct histogram *h, const struct event *e);
void histogram_print(const struct histogram *h, FILE *fp);

#endif /* __HISTOGRAM_H */
