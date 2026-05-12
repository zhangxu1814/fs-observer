#ifndef __FS_OBSERVER_H
#define __FS_OBSERVER_H

#define MAX_COMM_LEN 16

/* bio 合并/分裂标记 */
#define BIO_FLAG_SPLIT        (1 << 0)
#define BIO_FLAG_BACK_MERGE   (1 << 1)
#define BIO_FLAG_FRONT_MERGE  (1 << 2)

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
    __u64 issue_ts;
    __u64 sector;
    __u32 bytes;
    __u32 flags;
};

/* Event sent to user-space via ringbuf */
struct event {
    __u32 pid;
    __u32 dev;
    __u64 ino;
    __u64 sector;
    __u32 bytes;
    __u32 flags;
    __u64 dirty_ts;
    __u64 submit_ts;
    __u64 issue_ts;
    __u64 complete_ts;
    __u64 issue_ts;
    __u32 flags;
    __s32 error;
    __u32 _pad2;
};

/* Bio event flags */
#define BIO_FLAG_SPLIT       (1U << 0)
#define BIO_FLAG_BACK_MERGE  (1U << 1)
#define BIO_FLAG_FRONT_MERGE (1U << 2)

/* Config map indices */
enum fs_config_key {
    CFG_TARGET_PID = 0,
    CFG_TARGET_DEV = 1,
    CFG_DIRTY_MAP_SIZE = 2,
    CFG_MAX,
};

#endif /* __FS_OBSERVER_H */
