#include "vmlinux.h"
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>
#include <bpf/bpf_core_read.h>
#include "fs_observer.h"

char LICENSE[] SEC("license") = "GPL";

/* -- BPF Maps -------------------------------------------------------- */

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

/* -- Helpers --------------------------------------------------------- */

static __always_inline int should_filter_pid(void)
{
    __u32 key = CFG_TARGET_PID;
    __u64 *val = bpf_map_lookup_elem(&config_map, &key);
    if (!val || *val == 0)
        return 0;
    __u64 target = *val;
    __u64 pid_tgid = bpf_get_current_pid_tgid();
    return (pid_tgid >> 32) != target;
}

/* -- Hook 1: __folio_mark_dirty -------------------------------------- */
/* Modern kernels (5.x+) use folio instead of buffer_head for write path.
 * __folio_mark_dirty is called when a folio is marked dirty, covering
 * both write() and mmap write paths. Folio is a wrapper around struct page;
 * for order-0 folios, the folio pointer equals the page pointer.
 */
SEC("kprobe/__folio_mark_dirty")
int BPF_KPROBE(trace_folio_mark_dirty, struct folio *folio)
{
    if (should_filter_pid())
        return 0;

    struct address_space *mapping = BPF_CORE_READ(folio, mapping);
    if (!mapping)
        return 0;

    struct inode *inode = BPF_CORE_READ(mapping, host);
    if (!inode)
        return 0;

    /* For order-0 folios, folio pointer == page pointer.
     * This is the common case (4KB pages). */
    __u64 page_ptr = (__u64)folio;
    struct dirty_ctx dctx = {};
    dctx.pid      = bpf_get_current_pid_tgid() >> 32;
    dctx.tgid     = bpf_get_current_pid_tgid() & 0xFFFFFFFF;
    dctx.dirty_ts = bpf_ktime_get_ns();
    dctx.ino      = BPF_CORE_READ(inode, i_ino);
    dctx.dev      = BPF_CORE_READ(inode, i_sb, s_dev);

    bpf_map_update_elem(&dirty_page_map, &page_ptr, &dctx, BPF_ANY);
    return 0;
}

/* -- Hook 2: submit_bio --------------------------------------------- */

SEC("kprobe/submit_bio")
int BPF_KPROBE(trace_submit_bio, struct bio *bio)
{
    struct bio_vec bvec;
    struct bio_vec *io_vec = BPF_CORE_READ(bio, bi_io_vec);
    if (!io_vec)
        return 0;

    bpf_probe_read_kernel(&bvec, sizeof(bvec), io_vec);
    struct page *page = bvec.bv_page;
    if (!page)
        return 0;

    __u64 page_ptr = (__u64)page;
    struct dirty_ctx *dirty = bpf_map_lookup_elem(&dirty_page_map, &page_ptr);
    if (!dirty)
        return 0;

    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx bctx = {};
    struct bvec_iter iter = {};
    bctx.pid       = dirty->pid;
    bctx.ino       = dirty->ino;
    bctx.dev       = dirty->dev;
    bctx.dirty_ts  = dirty->dirty_ts;
    bctx.submit_ts = bpf_ktime_get_ns();

    BPF_CORE_READ_INTO(&iter, bio, bi_iter);
    bctx.sector    = iter.bi_sector;
    bctx.bytes     = iter.bi_size;

    bpf_map_update_elem(&bio_map, &bio_ptr, &bctx, BPF_ANY);
    return 0;
}

/* -- Hook 2.5: blk_mq_start_request (issue timestamp) ------------------ */
/* Called when a request is dispatched to the device driver.
 * One request may contain multiple merged bios (linked via bi_next).
 * Walk the chain and stamp issue_ts on each bio in bio_map. */

SEC("kprobe/blk_mq_start_request")
int BPF_KPROBE(trace_blk_mq_start_request, struct request *rq)
{
    struct bio *bio = BPF_CORE_READ(rq, bio);

    #pragma unroll
    for (int i = 0; i < 8; i++) {
        if (!bio)
            break;

        __u64 bio_ptr = (__u64)bio;
        struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
        if (bctx) {
            struct bio_ctx updated = *bctx;
            updated.issue_ts = bpf_ktime_get_ns();
            bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
        }

        bio = BPF_CORE_READ(bio, bi_next);
    }
    return 0;
}

/* -- Hook 2.6: block_split (bio split marker) -------------------------- */
/* When a bio is split, the original bio is truncated and a new bio is
 * created (which goes through submit_bio again). Mark the original bio. */

SEC("tp/block/block_split")
int handle_block_split(struct bpf_raw_tracepoint_args *args)
{
    struct bio *bio = (void *)args->args[1];
    __u64 bio_ptr = (__u64)bio;

    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (bctx) {
        struct bio_ctx updated = *bctx;
        updated.flags |= BIO_FLAG_SPLIT;
        bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
    }
    return 0;
}

/* -- Hook 2.7: block_bio_backmerge (bio merge marker) ------------------ */

SEC("tp/block/block_bio_backmerge")
int handle_block_bio_backmerge(struct bpf_raw_tracepoint_args *args)
{
    struct bio *bio = (void *)args->args[2];
    __u64 bio_ptr = (__u64)bio;

    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (bctx) {
        struct bio_ctx updated = *bctx;
        updated.flags |= BIO_FLAG_BACK_MERGE;
        bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
    }
    return 0;
}

/* -- Hook 2.8: block_bio_frontmerge (bio merge marker) ----------------- */

SEC("tp/block/block_bio_frontmerge")
int handle_block_bio_frontmerge(struct bpf_raw_tracepoint_args *args)
{
    struct bio *bio = (void *)args->args[2];
    __u64 bio_ptr = (__u64)bio;

    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (bctx) {
        struct bio_ctx updated = *bctx;
        updated.flags |= BIO_FLAG_FRONT_MERGE;
        bpf_map_update_elem(&bio_map, &bio_ptr, &updated, BPF_EXIST);
    }
    return 0;
}

/* -- Hook 3: bio_endio ---------------------------------------------- */

SEC("kprobe/bio_endio")
int BPF_KPROBE(trace_bio_endio, struct bio *bio)
{
    __u64 bio_ptr = (__u64)bio;
    struct bio_ctx *bctx = bpf_map_lookup_elem(&bio_map, &bio_ptr);
    if (!bctx)
        return 0;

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
    e->flags       = bctx->flags;
    e->issue_ts    = bctx->issue_ts;
    e->error       = BPF_CORE_READ(bio, bi_status);

    bpf_ringbuf_submit(e, 0);
    bpf_map_delete_elem(&bio_map, &bio_ptr);
    return 0;
}
