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
enum fs_config_key {
    CFG_TARGET_PID = 0,
    CFG_TARGET_DEV = 1,
    CFG_DIRTY_MAP_SIZE = 2,
    CFG_MAX,
};

#endif /* __FS_OBSERVER_H */
