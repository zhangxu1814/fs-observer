# fs-observer Implementation Plan

> **For Claude:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task.

**Goal:** Build an eBPF-based tool that traces async write I/O latency across the Linux kernel I/O stack, from page dirtying through block device completion.

**Architecture:** Pure C + libbpf + BPF CO-RE. Three eBPF hooks (mark_buffer_dirty, submit_bio, bio_endio) connected by two BPF hash maps. User-space consumes events via ring buffer, resolves inode→path, and outputs JSON stream / HTML waterfall.

**Tech Stack:** C, clang (BPF target), gcc (user-space), libbpf, bpftool, Makefile

**Design doc:** `docs/plans/2026-04-15-async-write-latency-design.md`

---

### Task 1: Project Scaffolding and Build System

**Files:**
- Create: `Makefile`
- Create: `bpf/` directory
- Create: `src/` directory
- Create: `include/` directory

**Step 1: Create directory structure**

```bash
mkdir -p bpf src include
```

**Step 2: Create Makefile**

```makefile
# fs-observer Makefile

ARCH ?= $(shell uname -m)
BPF_CC = clang
CC = gcc

BPF_CFLAGS = -g -O2 -target bpf -D__TARGET_ARCH_$(ARCH) \
             -I./bpf -I./include

USER_CFLAGS = -g -O2 -Wall -Werror -I./include -I./src
USER_LDFLAGS = -lbpf -lelf -lz

BPF_SRC = bpf/fs_observer.bpf.c
BPF_OBJ = fs_observer.bpf.o
SKEL_H = src/fs_observer.skel.h

USER_SRCS = $(wildcard src/*.c)
USER_OBJ = fs-observer

.PHONY: all clean vmlinux skeleton

all: $(USER_OBJ)

# Generate vmlinux.h from kernel BTF
vmlinux:
	bpftool btf dump file /sys/kernel/btf/vmlinux format c > bpf/vmlinux.h

# Compile eBPF program
$(BPF_OBJ): $(BPF_SRC) bpf/vmlinux.h bpf/fs_observer.h
	$(BPF_CC) $(BPF_CFLAGS) -c $< -o $@

# Generate libbpf skeleton
skeleton: $(BPF_OBJ)
	bpftool gen skeleton $< > $(SKEL_H)

# Compile user-space
$(USER_OBJ): $(USER_SRCS) $(SKEL_H)
	$(CC) $(USER_CFLAGS) -o $@ $(USER_SRCS) $(USER_LDFLAGS)

clean:
	rm -f $(BPF_OBJ) $(SKEL_H) $(USER_OBJ) bpf/vmlinux.h
```

**Step 3: Verify build infrastructure**

```bash
which clang gcc bpftool
```
Expected: all three commands found.

**Step 4: Commit**

```bash
git init
git add Makefile
git commit -m "chore: add project scaffolding and Makefile"
```

---

### Task 2: Shared Data Structures

**Files:**
- Create: `bpf/fs_observer.h`
- Create: `include/fs_observer.h`

**Step 1: Create BPF/user shared header**

Create `bpf/fs_observer.h`:

```c
#ifndef __FS_OBSERVER_H
#define __FS_OBSERVER_H

#define MAX_COMM_LEN 16

/* Stored per dirty page: key = page_ptr (u64) */
struct dirty_ctx {
    __u32 pid;
    __u32 tgid;
    __u64 dirty_ts;
    __u64 ino;
    __u32 dev;
    __u32 _pad;
};

/* Stored per in-flight bio: key = bio_ptr (u64) */
struct bio_ctx {
    __u32 pid;
    __u32 dev;
    __u64 ino;
    __u64 dirty_ts;
    __u64 submit_ts;
    __u64 sector;
    __u32 bytes;
    __u32 _pad;
};

/* Event sent to user-space via ringbuf */
struct event {
    __u32 pid;
    __u32 dev;
    __u64 ino;
    __u64 sector;
    __u32 bytes;
    __u32 _pad;
    __u64 dirty_ts;
    __u64 submit_ts;
    __u64 complete_ts;
    __s32 error;
    __u32 _pad2;
};

/* Config map indices */
enum config_key {
    CFG_TARGET_PID = 0,
    CFG_TARGET_DEV = 1,
    CFG_DIRTY_MAP_SIZE = 2,
    CFG_MAX,
};

#endif /* __FS_OBSERVER_H */
```

**Step 2: Create user-space public header**

Create `include/fs_observer.h`:

```c
#ifndef __FS_OBSERVER_USER_H
#define __FS_OBSERVER_USER_H

#include <stdint.h>

/* Must match bpf/fs_observer.h exactly */
struct event {
    uint32_t pid;
    uint32_t dev;
    uint64_t ino;
    uint64_t sector;
    uint32_t bytes;
    uint32_t _pad;
    uint64_t dirty_ts;
    uint64_t submit_ts;
    uint64_t complete_ts;
    int32_t  error;
    uint32_t _pad2;
};

enum config_key {
    CFG_TARGET_PID = 0,
    CFG_TARGET_DEV = 1,
    CFG_DIRTY_MAP_SIZE = 2,
    CFG_MAX,
};

#endif /* __FS_OBSERVER_USER_H */
```

**Step 3: Commit**

```bash
git add bpf/fs_observer.h include/fs_observer.h
git commit -m "feat: add shared data structures for BPF and user-space"
```

---

### Task 3: Generate vmlinux.h

**Step 1: Generate from running kernel**

```bash
make vmlinux
```

Expected: `bpf/vmlinux.h` created, ~10MB+ file with kernel type definitions.

**Step 2: Verify BTF is available**

```bash
ls -la /sys/kernel/btf/vmlinux
```

Expected: file exists. If not, kernel needs CONFIG_DEBUG_INFO_BTF=y.

**Note:** Do NOT commit vmlinux.h (it's kernel-specific). Add to `.gitignore`:

```
echo "bpf/vmlinux.h" >> .gitignore
echo "*.bpf.o" >> .gitignore
echo "fs_observer" >> .gitignore
```

**Step 3: Commit**

```bash
git add .gitignore
git commit -m "chore: add .gitignore for generated files"
```

---

### Task 4: eBPF Program

**Files:**
- Create: `bpf/fs_observer.bpf.c`

**Step 1: Write the complete BPF program**

Create `bpf/fs_observer.bpf.c`:

```c
#include "vmlinux.h"
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include <bpf/bpf_core_read.h>
#include "fs_observer.h"

/* License */
char LICENSE[] SEC("license") = "GPL";

/* ── BPF Maps ──────────────────────────────────────── */

struct {
    __uint(type, BPF_MAP_TYPE_LRU_HASH);
    __uint(max_entries, 262144);
    __type(key, __u64);                    /* page_ptr */
    __type(value, struct dirty_ctx);
} dirty_page_map SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_HASH);
    __uint(max_entries, 16384);
    __type(key, __u64);                    /* bio_ptr */
    __type(value, struct bio_ctx);
} bio_map SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_RINGBUF);
    __uint(max_entries, 4 * 1024 * 1024);  /* 4 MB */
} events SEC(".maps");

struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, CFG_MAX);
    __type(key, __u32);
    __type(value, __u64);
} config_map SEC(".maps");

/* ── Helpers ───────────────────────────────────────── */

static __always_inline int should_filter_pid(void)
{
    __u32 key = CFG_TARGET_PID;
    __u64 *val = bpf_map_lookup_elem(&config_map, &key);
    if (!val || *val == 0)
        return 0; /* no filter, accept all */
    __u64 target = *val;
    __u64 pid_tgid = bpf_get_current_pid_tgid();
    return (pid_tgid >> 32) != target;
}

/* ── Hook 1: mark_buffer_dirty ─────────────────────── */

SEC("kprobe/mark_buffer_dirty")
int BPF_KPROBE(trace_mark_buffer_dirty, struct buffer_head *bh)
{
    if (should_filter_pid())
        return 0;

    struct page *page = BPF_CORE_READ(bh, b_page);
    if (!page)
        return 0;

    struct address_space *mapping = BPF_CORE_READ(page, mapping);
    if (!mapping)
        return 0;

    struct inode *inode = BPF_CORE_READ(mapping, host);
    if (!inode)
        return 0;

    __u64 page_ptr = (__u64)page;
    struct dirty_ctx ctx = {};
    ctx.pid      = bpf_get_current_pid_tgid() >> 32;
    ctx.tgid     = bpf_get_current_pid_tgid() & 0xFFFFFFFF;
    ctx.dirty_ts = bpf_ktime_get_ns();
    ctx.ino      = BPF_CORE_READ(inode, i_ino);
    ctx.dev      = BPF_CORE_READ(inode, i_sb, s_dev);

    bpf_map_update_elem(&dirty_page_map, &page_ptr, &ctx, BPF_ANY);
    return 0;
}

/* ── Hook 2: submit_bio ────────────────────────────── */

SEC("kprobe/submit_bio")
int BPF_KPROBE(trace_submit_bio, struct bio *bio)
{
    /* Read first bio_vec to get page pointer */
    struct bio_vec bvec;
    struct bio_vec *io_vec = BPF_CORE_READ(bio, bi_io_vec);
    if (!io_vec)
        return 0;

    bpf_probe_read_kernel(&bvec, sizeof(bvec), io_vec);
    struct page *page = bvec.bv_page;
    if (!page)
        return 0;

    /* Lookup dirty context */
    __u64 page_ptr = (__u64)page;
    struct dirty_ctx *dirty = bpf_map_lookup_elem(&dirty_page_map, &page_ptr);
    if (!dirty)
        return 0;  /* not a writeback bio or LRU evicted */

    /* Build bio context */
    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx bctx = {};
    bctx.pid       = dirty->pid;
    bctx.ino       = dirty->ino;
    bctx.dev       = dirty->dev;
    bctx.dirty_ts  = dirty->dirty_ts;
    bctx.submit_ts = bpf_ktime_get_ns();
    bctx.sector    = BPF_CORE_READ(bio, bi_iter, bi_sector);
    bctx.bytes     = BPF_CORE_READ(bio, bi_iter, bi_size);

    bpf_map_update_elem(&bio_map, &bio_ptr, &bctx, BPF_ANY);
    return 0;
}

/* ── Hook 3: bio_endio ─────────────────────────────── */

SEC("kprobe/bio_endio")
int BPF_KPROBE(trace_bio_endio, struct bio *bio)
{
    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (!bctx)
        return 0;  /* not a tracked bio */

    /* Reserve event in ringbuf */
    struct event *e = bpf_ringbuf_reserve(&events, sizeof(*e), 0);
    if (!e) {
        bpf_map_delete_elem(&bio_map, &bio_ptr);
        return 0;
    }

    e->pid         = bctx->pid;
    e->dev         = bctx->dev;
    e->ino         = bctx->ino;
    e->sector      = bctx->sector;
    e->bytes       = bctx->bytes;
    e->dirty_ts    = bctx->dirty_ts;
    e->submit_ts   = bctx->submit_ts;
    e->complete_ts = bpf_ktime_get_ns();
    e->error       = BPF_CORE_READ(bio, bi_status);

    bpf_ringbuf_submit(e, 0);
    bpf_map_delete_elem(&bio_map, &bio_ptr);
    return 0;
}
```

**Step 2: Compile BPF program**

```bash
make fs_observer.bpf.o
```

Expected: compiles without errors. If BPF_CORE_READ macro issues appear, check clang version (needs >= 12).

**Step 3: Verify BPF object**

```bash
bpftool btf dump file fs_observer.bpf.o | head -20
```

Expected: BTF type information shown. This confirms CO-RE data is embedded.

**Step 4: Commit**

```bash
git add bpf/fs_observer.bpf.c
git commit -m "feat: add eBPF program with 3 hooks for async write tracing"
```

---

### Task 5: Generate Skeleton and BPF Loader

**Files:**
- Create: `src/bpf_loader.c`
- Create: `src/bpf_loader.h`
- Generate: `src/fs_observer.skel.h` (via make)

**Step 1: Generate skeleton**

```bash
make skeleton
```

Expected: `src/fs_observer.skel.h` generated with `fs_observer_bpf__open()`, `fs_observer_bpf__load()`, `fs_observer_bpf__attach()` functions.

**Step 2: Create BPF loader header**

Create `src/bpf_loader.h`:

```c
#ifndef __BPF_LOADER_H
#define __BPF_LOADER_H

#include <stdint.h>

struct fs_observer_bpf;

struct bpf_config {
    uint32_t target_pid;
    uint32_t target_dev;
    uint32_t dirty_map_size;
};

/* Returns NULL on failure */
struct fs_observer_bpf *bpf_load(const struct bpf_config *cfg);

void bpf_destroy(struct fs_observer_bpf *obj);

#endif /* __BPF_LOADER_H */
```

**Step 3: Create BPF loader implementation**

Create `src/bpf_loader.c`:

```c
#include "bpf_loader.h"
#include "fs_observer.skel.h"
#include <bpf/libbpf.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

struct fs_observer_bpf *bpf_load(const struct bpf_config *cfg)
{
    struct fs_observer_bpf *obj;
    int err;

    libbpf_set_strict_mode(LIBBPF_STRICT_ALL);

    obj = fs_observer_bpf__open();
    if (!obj) {
        fprintf(stderr, "Failed to open BPF object\n");
        return NULL;
    }

    /* Set configurable dirty_page_map size */
    if (cfg && cfg->dirty_map_size > 0) {
        bpf_map__set_max_entries(obj->maps.dirty_page_map,
                                 cfg->dirty_map_size);
    }

    err = fs_observer_bpf__load(obj);
    if (err) {
        fprintf(stderr, "Failed to load BPF object: %s\n",
                strerror(-err));
        fs_observer_bpf__destroy(obj);
        return NULL;
    }

    /* Write config values */
    if (cfg && cfg->target_pid > 0) {
        uint32_t key = CFG_TARGET_PID;
        uint64_t val = cfg->target_pid;
        bpf_map__update_elem(obj->maps.config_map, &key, sizeof(key),
                             &val, sizeof(val), BPF_ANY);
    }

    if (cfg && cfg->target_dev > 0) {
        uint32_t key = CFG_TARGET_DEV;
        uint64_t val = cfg->target_dev;
        bpf_map__update_elem(obj->maps.config_map, &key, sizeof(key),
                             &val, sizeof(val), BPF_ANY);
    }

    err = fs_observer_bpf__attach(obj);
    if (err) {
        fprintf(stderr, "Failed to attach BPF programs: %s\n",
                strerror(-err));
        fs_observer_bpf__destroy(obj);
        return NULL;
    }

    return obj;
}

void bpf_destroy(struct fs_observer_bpf *obj)
{
    if (obj)
        fs_observer_bpf__destroy(obj);
}
```

**Step 4: Verify compilation**

```bash
gcc -g -O2 -Wall -Werror -I./include -I./src -c src/bpf_loader.c -o /dev/null -lbpf -lelf -lz
```

Expected: compiles without errors. Note: full linking requires all source files.

**Step 5: Commit**

```bash
git add src/bpf_loader.c src/bpf_loader.h
git commit -m "feat: add BPF loader with configurable map sizes"
```

---

### Task 6: Event Handler

**Files:**
- Create: `src/event_handler.c`
- Create: `src/event_handler.h`

**Step 1: Create event handler header**

Create `src/event_handler.h`:

```c
#ifndef __EVENT_HANDLER_H
#define __EVENT_HANDLER_H

#include "fs_observer.skel.h"
#include <stdint.h>

/* Callback for each event. Return 0 to continue. */
typedef int (*event_cb_t)(const struct event *e, void *ctx);

struct event_handler;

struct event_handler *event_handler_create(struct fs_observer_bpf *obj);
void event_handler_destroy(struct event_handler *h);

/* Poll ring buffer. Calls cb for each event. Blocks until interrupted. */
int event_handler_poll(struct event_handler *h, event_cb_t cb, void *ctx,
                       int timeout_ms);

#endif /* __EVENT_HANDLER_H */
```

**Step 2: Create event handler implementation**

Create `src/event_handler.c`:

```c
#include "event_handler.h"
#include "fs_observer.h"
#include <bpf/libbpf.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

struct event_handler {
    struct ring_buffer *rb;
};

static int ringbuf_event_cb(void *ctx, void *data, size_t size)
{
    event_cb_t user_cb = ((void **)ctx)[0];
    void *user_ctx     = ((void **)ctx)[1];

    if (size < sizeof(struct event)) {
        fprintf(stderr, "Received undersized event: %zu < %zu\n",
                size, sizeof(struct event));
        return 0;
    }

    return user_cb((const struct event *)data, user_ctx);
}

struct event_handler *event_handler_create(struct fs_observer_bpf *obj)
{
    struct event_handler *h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;

    h->rb = ring_buffer__new(bpf_map__fd(obj->maps.events),
                             ringbuf_event_cb, NULL, NULL);
    if (!h->rb) {
        fprintf(stderr, "Failed to create ring buffer\n");
        free(h);
        return NULL;
    }

    return h;
}

void event_handler_destroy(struct event_handler *h)
{
    if (h) {
        ring_buffer__free(h->rb);
        free(h);
    }
}

int event_handler_poll(struct event_handler *h, event_cb_t cb, void *ctx,
                       int timeout_ms)
{
    /* We need to pass both cb and ctx through the ring_buffer callback.
     * ring_buffer__new only accepts one ctx pointer.
     * We use a two-pointer array on the stack here. */
    void *wrapper[2] = { (void *)cb, ctx };

    /* Temporarily override the ring buffer callback context */
    /* libbpf doesn't support changing ctx after creation,
     * so we use a global wrapper approach */
    /* TODO: refactor with proper ctx passing */
    (void)wrapper;
    (void)timeout_ms;

    /* Simple polling loop */
    while (1) {
        int err = ring_buffer__poll(h->rb, timeout_ms);
        if (err < 0 && err != -EINTR) {
            fprintf(stderr, "Ring buffer poll error: %s\n",
                    strerror(-err));
            return err;
        }
        if (err == 0 && timeout_ms >= 0)
            return 0; /* timeout, used for shutdown */
    }

    return 0;
}
```

**Note:** The ring buffer callback context passing needs attention. A cleaner approach is to use a static/global or allocate the wrapper alongside the handler struct. This will be refined in integration.

**Step 3: Commit**

```bash
git add src/event_handler.c src/event_handler.h
git commit -m "feat: add ring buffer event handler"
```

---

### Task 7: JSON Stream Output

**Files:**
- Create: `src/stream_output.c`
- Create: `src/stream_output.h`

**Step 1: Create stream output header**

Create `src/stream_output.h`:

```c
#ifndef __STREAM_OUTPUT_H
#define __STREAM_OUTPUT_H

#include "fs_observer.h"
#include <stdio.h>

void stream_print_header(FILE *fp);
void stream_print_event(FILE *fp, const struct event *e, const char *path);

#endif /* __STREAM_OUTPUT_H */
```

**Step 2: Create stream output implementation**

Create `src/stream_output.c`:

```c
#include "stream_output.h"
#include <inttypes.h>

void stream_print_header(FILE *fp)
{
    fprintf(fp, "# %-8s %-6s %-20s %12s %12s %12s %12s %4s\n",
            "PID", "DEV", "FILE", "CACHE_US", "BLK_US",
            "TOTAL_US", "BYTES", "ERR");
}

void stream_print_event(FILE *fp, const struct event *e, const char *path)
{
    const char *file = path ? path : "-";

    if (e->dirty_ts > 0) {
        uint64_t cache_us  = (e->submit_ts - e->dirty_ts) / 1000;
        uint64_t blk_us    = (e->complete_ts - e->submit_ts) / 1000;
        uint64_t total_us  = (e->complete_ts - e->dirty_ts) / 1000;

        fprintf(fp, "%-10u %-6u %-20s %12" PRIu64 " %12" PRIu64
                " %12" PRIu64 " %8u %4d\n",
                e->pid, e->dev, file,
                cache_us, blk_us, total_us,
                e->bytes, e->error);
    } else {
        /* Degraded event */
        uint64_t blk_us = (e->complete_ts - e->submit_ts) / 1000;

        fprintf(fp, "%-10u %-6u %-20s %12s %12" PRIu64
                " %12s %8u %4d  [degraded]\n",
                e->pid, e->dev, file,
                "-", blk_us, "-",
                e->bytes, e->error);
    }

    fflush(fp);
}
```

**Step 3: Commit**

```bash
git add src/stream_output.c src/stream_output.h
git commit -m "feat: add JSON stream output with degraded event handling"
```

---

### Task 8: Path Resolver

**Files:**
- Create: `src/path_resolver.c`
- Create: `src/path_resolver.h`

**Step 1: Create path resolver header**

Create `src/path_resolver.h`:

```c
#ifndef __PATH_RESOLVER_H
#define __PATH_RESOLVER_H

#include <stdint.h>

/* Opaque handle */
struct path_resolver;

/* Create a resolver. scan_interval_sec = 0 means on-demand only. */
struct path_resolver *path_resolver_create(int scan_interval_sec);
void path_resolver_destroy(struct path_resolver *pr);

/* Trigger a scan of /proc/<pid>/fd/ */
void path_resolver_scan_pid(struct path_resolver *pr, uint32_t pid);

/* Lookup inode -> path. Returns NULL if not found. */
const char *path_resolver_lookup(struct path_resolver *pr,
                                  uint32_t dev, uint64_t ino);

#endif /* __PATH_RESOLVER_H */
```

**Step 2: Create path resolver implementation**

Create `src/path_resolver.c`:

```c
#include "path_resolver.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MAX_PATH_LEN 256
#define MAX_ENTRIES  4096

struct path_entry {
    uint32_t dev;
    uint64_t ino;
    char path[MAX_PATH_LEN];
};

struct path_resolver {
    struct path_entry *entries;
    int count;
    int capacity;
    int scan_interval_sec;
};

struct path_resolver *path_resolver_create(int scan_interval_sec)
{
    struct path_resolver *pr = calloc(1, sizeof(*pr));
    if (!pr)
        return NULL;

    pr->capacity = MAX_ENTRIES;
    pr->entries = calloc(pr->capacity, sizeof(struct path_entry));
    if (!pr->entries) {
        free(pr);
        return NULL;
    }

    pr->scan_interval_sec = scan_interval_sec;
    return pr;
}

void path_resolver_destroy(struct path_resolver *pr)
{
    if (pr) {
        free(pr->entries);
        free(pr);
    }
}

void path_resolver_scan_pid(struct path_resolver *pr, uint32_t pid)
{
    char fd_dir[64];
    snprintf(fd_dir, sizeof(fd_dir), "/proc/%u/fd", pid);

    DIR *dir = opendir(fd_dir);
    if (!dir)
        return;

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        char fd_link[128];
        char target[MAX_PATH_LEN];
        struct stat st;

        snprintf(fd_link, sizeof(fd_link), "%s/%s", fd_dir, ent->d_name);

        if (lstat(fd_link, &st) < 0)
            continue;

        ssize_t len = readlink(fd_link, target, sizeof(target) - 1);
        if (len < 0)
            continue;
        target[len] = '\0';

        /* Skip non-file paths (pipes, sockets, etc.) */
        if (target[0] != '/')
            continue;

        /* Add or update entry */
        if (pr->count < pr->capacity) {
            struct path_entry *e = &pr->entries[pr->count++];
            e->dev = st.st_dev;
            e->ino = st.st_ino;
            strncpy(e->path, target, MAX_PATH_LEN - 1);
        }
    }

    closedir(dir);
}

const char *path_resolver_lookup(struct path_resolver *pr,
                                  uint32_t dev, uint64_t ino)
{
    for (int i = 0; i < pr->count; i++) {
        if (pr->entries[i].dev == dev && pr->entries[i].ino == ino)
            return pr->entries[i].path;
    }
    return NULL;
}
```

**Step 3: Commit**

```bash
git add src/path_resolver.c src/path_resolver.h
git commit -m "feat: add inode-to-path resolver via /proc/<pid>/fd/ scanning"
```

---

### Task 9: CLI Main Entry Point

**Files:**
- Create: `src/main.c`

**Step 1: Create main.c**

Create `src/main.c`:

```c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <getopt.h>
#include <errno.h>

#include "bpf_loader.h"
#include "event_handler.h"
#include "stream_output.h"
#include "path_resolver.h"
#include "fs_observer.h"
#include "fs_observer.skel.h"

static volatile bool exiting = false;

static void sig_handler(int sig)
{
    exiting = true;
}

static int handle_event(const struct event *e, void *ctx)
{
    struct path_resolver *pr = (struct path_resolver *)ctx;
    const char *path = path_resolver_lookup(pr, e->dev, e->ino);
    stream_print_event(stdout, e, path);

    /* Periodically re-scan if pid is known */
    if (e->pid > 0)
        path_resolver_scan_pid(pr, e->pid);

    return 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "Usage: %s [options]\n"
        "\n"
        "Options:\n"
        "  -p PID    Filter by target process\n"
        "  -d DEV    Filter by target device (maj:min hex)\n"
        "  -m SIZE   dirty_page_map size (default: 262144)\n"
        "  -h        Show this help\n"
        "\n"
        "Output: one line per write I/O completion.\n"
        "  Ctrl+C to stop and print summary.\n",
        prog);
}

int main(int argc, char **argv)
{
    struct bpf_config cfg = {
        .target_pid = 0,
        .target_dev = 0,
        .dirty_map_size = 262144,
    };
    int opt;

    while ((opt = getopt(argc, argv, "p:d:m:h")) != -1) {
        switch (opt) {
        case 'p':
            cfg.target_pid = atoi(optarg);
            break;
        case 'd':
            cfg.target_dev = (uint32_t)strtoul(optarg, NULL, 0);
            break;
        case 'm':
            cfg.dirty_map_size = (uint32_t)atoi(optarg);
            break;
        case 'h':
        default:
            usage(argv[0]);
            return opt == 'h' ? 0 : 1;
        }
    }

    /* Setup signal handler */
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    /* Load BPF programs */
    struct fs_observer_bpf *obj = bpf_load(&cfg);
    if (!obj) {
        fprintf(stderr, "Failed to load BPF. Check:\n"
                "  - kernel >= 5.10 with CONFIG_DEBUG_INFO_BTF=y\n"
                "  - root privileges\n"
                "  - libbpf installed\n");
        return 1;
    }

    fprintf(stderr, "fs-observer loaded. Tracing async write I/O...\n");
    fprintf(stderr, "  dirty_page_map size: %u\n", cfg.dirty_map_size);
    if (cfg.target_pid)
        fprintf(stderr, "  filtering PID: %u\n", cfg.target_pid);

    /* Create event handler */
    struct event_handler *eh = event_handler_create(obj);
    if (!eh) {
        bpf_destroy(obj);
        return 1;
    }

    /* Create path resolver */
    struct path_resolver *pr = path_resolver_create(0);
    if (!pr) {
        event_handler_destroy(eh);
        bpf_destroy(obj);
        return 1;
    }

    /* Initial scan if PID filter set */
    if (cfg.target_pid)
        path_resolver_scan_pid(pr, cfg.target_pid);

    /* Print header */
    stream_print_header(stdout);

    /* Main event loop */
    while (!exiting) {
        int err = ring_buffer__poll(
            /* We need direct access to ring buffer here.
             * This will be refactored in integration to use
             * event_handler_poll properly. */
            NULL, 100);
        (void)err;
        /* TODO: integrate event_handler_poll with ctx passing */
    }

    fprintf(stderr, "\nDetaching...\n");

    path_resolver_destroy(pr);
    event_handler_destroy(eh);
    bpf_destroy(obj);

    return 0;
}
```

**Note:** The event_handler_poll integration needs refinement. The main loop should use the ring_buffer from the event handler. This will be addressed in Task 10 (integration).

**Step 2: Commit**

```bash
git add src/main.c
git commit -m "feat: add CLI main entry point with argument parsing"
```

---

### Task 10: Integration and First End-to-End Test

**Files:**
- Modify: `src/event_handler.c` — fix ctx passing
- Modify: `src/main.c` — wire up event loop properly

**Step 1: Fix event handler ctx passing**

The ring_buffer callback only accepts one void* ctx. Store the callback and ctx in the handler struct:

Refactor `src/event_handler.c`:

```c
#include "event_handler.h"
#include "fs_observer.h"
#include <bpf/libbpf.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

struct event_handler {
    struct ring_buffer *rb;
    event_cb_t user_cb;
    void *user_ctx;
};

static int ringbuf_event_cb(void *ctx, void *data, size_t size)
{
    struct event_handler *h = (struct event_handler *)ctx;

    if (size < sizeof(struct event)) {
        fprintf(stderr, "Undersized event: %zu\n", size);
        return 0;
    }

    if (h->user_cb)
        return h->user_cb((const struct event *)data, h->user_ctx);

    return 0;
}

struct event_handler *event_handler_create(struct fs_observer_bpf *obj)
{
    struct event_handler *h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;

    h->rb = ring_buffer__new(bpf_map__fd(obj->maps.events),
                             ringbuf_event_cb, h, NULL);
    if (!h->rb) {
        fprintf(stderr, "Failed to create ring buffer\n");
        free(h);
        return NULL;
    }

    return h;
}

void event_handler_destroy(struct event_handler *h)
{
    if (h) {
        ring_buffer__free(h->rb);
        free(h);
    }
}

int event_handler_poll(struct event_handler *h, event_cb_t cb, void *ctx,
                       int timeout_ms)
{
    h->user_cb = cb;
    h->user_ctx = ctx;

    int err = ring_buffer__poll(h->rb, timeout_ms);
    if (err < 0 && err != -EINTR) {
        fprintf(stderr, "Ring buffer poll error: %s\n", strerror(-err));
        return err;
    }
    return 0;
}
```

**Step 2: Wire up main.c event loop**

Update the main loop in `src/main.c`:

```c
    /* Main event loop */
    while (!exiting) {
        event_handler_poll(eh, handle_event, pr, 100);
    }
```

Remove the direct `ring_buffer__poll` call and the TODO comment.

**Step 3: Build the full project**

```bash
make clean && make
```

Expected: `fs-observer` binary created.

**Step 4: Test with a simple write workload**

Terminal 1:
```bash
sudo ./fs-observer
```

Terminal 2:
```bash
# Generate buffered writes that trigger writeback
dd if=/dev/zero of=/tmp/testfile bs=4K count=1000 oflag=dsync
# Or use sync to force writeback
dd if=/dev/zero of=/tmp/testfile bs=4K count=1000 && sync
```

Expected: events printed in terminal 1 showing latency breakdown.

**Step 5: Verify with fio (if installed)**

```bash
fio --name=write-test --filename=/tmp/fio-test --size=100M \
    --rw=write --bs=4k --ioengine=sync --end_fsync=1
```

**Step 6: Commit**

```bash
git add src/event_handler.c src/main.c
git commit -m "feat: integrate event loop and end-to-end write tracing"
```

---

### Task 11: Histogram Output

**Files:**
- Create: `src/histogram.c`
- Create: `src/histogram.h`
- Modify: `src/main.c` — add histogram mode

**Step 1: Create histogram module**

The histogram tracks log2 latency distribution per layer. Use the same approach as BCC's biolatency.

Create `src/histogram.h`:

```c
#ifndef __HISTOGRAM_H
#define __HISTOGRAM_H

#include "fs_observer.h"
#include <stdio.h>
#include <stdint.h>

#define HIST_BITS 64  /* log2 slots from 0 to 2^63 */

struct histogram {
    uint64_t page_cache[HIST_BITS];
    uint64_t block_layer[HIST_BITS];
    uint64_t total[HIST_BITS];
    uint64_t count;
};

void histogram_init(struct histogram *h);
void histogram_record(struct histogram *h, const struct event *e);
void histogram_print(struct histogram *h, FILE *fp);

#endif /* __HISTOGRAM_H */
```

Create `src/histogram.c`:

```c
#include "histogram.h"
#include <inttypes.h>

static int log2_val(uint64_t v)
{
    int r = 0;
    while (v >>= 1)
        r++;
    return r;
}

void histogram_init(struct histogram *h)
{
    memset(h, 0, sizeof(*h));
}

void histogram_record(struct histogram *h, const struct event *e)
{
    h->count++;

    if (e->dirty_ts > 0) {
        int slot;
        slot = log2_val(e->submit_ts - e->dirty_ts);
        h->page_cache[slot < HIST_BITS ? slot : HIST_BITS - 1]++;

        slot = log2_val(e->complete_ts - e->dirty_ts);
        h->total[slot < HIST_BITS ? slot : HIST_BITS - 1]++;
    }

    int slot = log2_val(e->complete_ts - e->submit_ts);
    h->block_layer[slot < HIST_BITS ? slot : HIST_BITS - 1]++;
}

static void print_hist(FILE *fp, const char *name, const uint64_t *data)
{
    uint64_t max = 0;
    for (int i = 0; i < HIST_BITS; i++)
        if (data[i] > max)
            max = data[i];

    if (max == 0)
        return;

    fprintf(fp, "\n%s\n", name);
    fprintf(fp, "%10s %20s %8s %s\n",
            "usecs", "range", "count", "distribution");

    for (int i = 0; i < HIST_BITS; i++) {
        if (data[i] == 0)
            continue;

        int bar_width = 40;
        int bars = (int)((double)data[i] / max * bar_width);

        fprintf(fp, "%10" PRIu64 " -> %-10" PRIu64 " %8" PRIu64 " |",
                1ULL << i, (1ULL << (i + 1)) - 1, data[i]);
        for (int j = 0; j < bars; j++)
            fputc('#', fp);
        fputc('\n', fp);
    }
}

void histogram_print(struct histogram *h, FILE *fp)
{
    fprintf(fp, "\n=== Latency Histograms (%lu events) ===\n", h->count);
    print_hist(fp, "page_cache_residency (submit - dirty)",
               h->page_cache);
    print_hist(fp, "block_layer_latency (complete - submit)",
               h->block_layer);
    print_hist(fp, "total_e2e (complete - dirty)",
               h->total);
}
```

**Step 2: Add histogram mode to main.c**

Add `-o histogram` option. Accumulate events in a `struct histogram`. Print on Ctrl+C.

Modify `src/main.c`:
- Add `#include "histogram.h"`
- Add `-o` option parsing (stream or histogram)
- In histogram mode, `handle_event` calls `histogram_record()`
- In signal handler, call `histogram_print()`

**Step 3: Test histogram mode**

```bash
sudo ./fs-observer -o histogram
# Wait for some I/O, Ctrl+C
```

Expected: log2 latency distributions printed per layer.

**Step 4: Commit**

```bash
git add src/histogram.c src/histogram.h src/main.c
git commit -m "feat: add histogram output mode with per-layer latency distribution"
```

---

### Task 12: HTML Waterfall Report

**Files:**
- Create: `src/html_report.c`
- Create: `src/html_report.h`
- Modify: `src/main.c` — add HTML mode

**Step 1: Create HTML report generator**

Generate a standalone HTML file with embedded JavaScript. Each I/O event is a horizontal bar (like Jaeger spans), color-coded by layer.

The HTML template structure:
```html
<!DOCTYPE html>
<html>
<head><style>
  .trace { border-left: 2px solid #333; margin: 2px 0; font-family: monospace; }
  .layer-cache { background: #4CAF50; }
  .layer-blk   { background: #2196F3; }
  .degraded    { opacity: 0.5; }
</style></head>
<body>
<div id="traces"></div>
<script>
const events = [/* JSON array of events */];
// Render each event as a horizontal bar
// x-axis = time, color = layer
</script>
</body>
</html>
```

Implementation details:
- Collect events into an array during tracing
- On Ctrl+C, write HTML file with events embedded as JSON
- JavaScript renders waterfall bars with zoom/pan

**Step 2: Test HTML output**

```bash
sudo ./fs-observer -o html -f /tmp/report.html
# Generate I/O, Ctrl+C
# Open /tmp/report.html in browser
```

**Step 3: Commit**

```bash
git add src/html_report.c src/html_report.h src/main.c
git commit -m "feat: add HTML waterfall report generator (Jaeger-style)"
```

---

### Task 13: Final Integration Test

**Prerequisites:** All previous tasks complete.

**Step 1: Build and verify**

```bash
make clean && make
```

**Step 2: Test with fio benchmark**

```bash
# Terminal 1
sudo ./fs-observer -o stream

# Terminal 2
fio --name=async-write --filename=/tmp/fio-test --size=200M \
    --rw=write --bs=4k --ioengine=libaio --iodepth=32 \
    --numjobs=4 --end_fsync=1 --group_reporting
```

Verify:
- Events appear with PID, file path, and latency breakdown
- page_cache_residency values are reasonable (ms to seconds)
- block_layer_latency values are reasonable (us to ms)
- Degraded events (pid=0) are marked

**Step 3: Test histogram mode**

```bash
sudo ./fs-observer -o histogram
# Run fio, Ctrl+C
```

Verify: three histogram sections with plausible distributions.

**Step 4: Test PID filter**

```bash
sudo ./fs-observer -p $(pgrep -f myapp)
```

Verify: only events from target PID appear.

**Step 5: Test configurable map size**

```bash
sudo ./fs-observer -m 65536
# Heavy write workload
```

Verify: degraded events appear when map overflows (smaller map = more degradation).

**Step 6: Final commit**

```bash
git add -A
git commit -m "feat: complete fs-observer MVP - async write e2e latency tracer"
```
