#ifndef __BPF_LOADER_H
#define __BPF_LOADER_H

#include <stdint.h>

struct fs_observer_bpf;

struct bpf_config {
    uint32_t target_pid;
    uint32_t target_dev;
    uint32_t dirty_map_size;
};

struct fs_observer_bpf *bpf_load(const struct bpf_config *cfg);
void bpf_destroy(struct fs_observer_bpf *obj);

#endif /* __BPF_LOADER_H */
