#include "bpf_loader.h"
#include "fs_observer.skel.h"
#include "fs_observer.h"

#include <bpf/libbpf.h>
#include <stdio.h>
#include <string.h>

#define MIN_DIRTY_MAP_SIZE  262144
#define MAX_DIRTY_MAP_SIZE 1048576

static uint32_t adaptive_dirty_map_size(void)
{
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp)
        return MIN_DIRTY_MAP_SIZE;

    char line[256];
    unsigned long dirty_kb = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (sscanf(line, "Dirty: %lu kB", &dirty_kb) == 1)
            break;
    }
    fclose(fp);

    if (dirty_kb == 0)
        return MIN_DIRTY_MAP_SIZE;

    /* Convert KB -> pages (4KB per page), 2x headroom */
    unsigned long dirty_pages = dirty_kb / 4;
    unsigned long size = dirty_pages * 2;

    if (size < MIN_DIRTY_MAP_SIZE)
        return MIN_DIRTY_MAP_SIZE;
    if (size > MAX_DIRTY_MAP_SIZE)
        return MAX_DIRTY_MAP_SIZE;

    return (uint32_t)size;
}

static int libbpf_print_fn(enum libbpf_print_level level,
                           const char *format, va_list args)
{
    if (level == LIBBPF_DEBUG)
        return 0;
    return vfprintf(stderr, format, args);
}

struct fs_observer_bpf *bpf_load(const struct bpf_config *cfg)
{
    struct fs_observer_bpf *obj;
    int err;

    libbpf_set_strict_mode(LIBBPF_STRICT_ALL);
    libbpf_set_print(libbpf_print_fn);

    obj = fs_observer_bpf__open();
    if (!obj) {
        fprintf(stderr, "Failed to open BPF object\n");
        return NULL;
    }

    /* Optionally resize dirty_page_map */
    if (cfg && cfg->dirty_map_size > 0) {
        err = bpf_map__set_max_entries(obj->maps.dirty_page_map,
                                       cfg->dirty_map_size);
        if (err) {
            fprintf(stderr, "Failed to resize dirty_page_map: %s\n",
                    strerror(-err));
            goto fail;
        }
    } else {
        uint32_t adaptive = adaptive_dirty_map_size();
        err = bpf_map__set_max_entries(obj->maps.dirty_page_map, adaptive);
        if (err) {
            fprintf(stderr, "Failed to resize dirty_page_map: %s\n",
                    strerror(-err));
            goto fail;
        }
    }

    err = fs_observer_bpf__load(obj);
    if (err) {
        fprintf(stderr, "Failed to load BPF object: %s\n", strerror(-err));
        goto fail;
    }

    /* Set config values */
    if (cfg) {
        uint32_t key;
        uint64_t val;

        if (cfg->target_pid) {
            key = CFG_TARGET_PID;
            val = cfg->target_pid;
            bpf_map__update_elem(obj->maps.config_map, &key, sizeof(key),
                                 &val, sizeof(val), BPF_ANY);
        }

        if (cfg->target_dev) {
            key = CFG_TARGET_DEV;
            val = cfg->target_dev;
            bpf_map__update_elem(obj->maps.config_map, &key, sizeof(key),
                                 &val, sizeof(val), BPF_ANY);
        }

        if (cfg->dirty_map_size) {
            key = CFG_DIRTY_MAP_SIZE;
            val = cfg->dirty_map_size;
            bpf_map__update_elem(obj->maps.config_map, &key, sizeof(key),
                                 &val, sizeof(val), BPF_ANY);
        }
    }

    err = fs_observer_bpf__attach(obj);
    if (err) {
        fprintf(stderr, "Failed to attach BPF programs: %s\n", strerror(-err));
        goto fail;
    }

    return obj;

fail:
    fs_observer_bpf__destroy(obj);
    return NULL;
}

void bpf_destroy(struct fs_observer_bpf *obj)
{
    if (obj)
        fs_observer_bpf__destroy(obj);
}
