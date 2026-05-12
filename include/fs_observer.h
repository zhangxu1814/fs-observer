#ifndef __FS_OBSERVER_USER_H
#define __FS_OBSERVER_USER_H

#include <stdint.h>

/* bio 合并/分裂标记 */
#define BIO_FLAG_SPLIT        (1 << 0)
#define BIO_FLAG_BACK_MERGE   (1 << 1)
#define BIO_FLAG_FRONT_MERGE  (1 << 2)

/* Must match bpf/fs_observer.h exactly */
struct event {
    uint32_t pid;
    uint32_t dev;
    uint64_t ino;
    uint64_t sector;
    uint32_t bytes;
    uint32_t flags;
    uint64_t dirty_ts;
    uint64_t submit_ts;
    uint64_t issue_ts;
    uint64_t complete_ts;
    uint64_t issue_ts;
    uint32_t flags;
    int32_t  error;
    uint32_t _pad2;
};

<<<<<<< HEAD
=======
/* Bio event flags (must match bpf/fs_observer.h) */
#define BIO_FLAG_SPLIT       (1U << 0)
#define BIO_FLAG_BACK_MERGE  (1U << 1)
#define BIO_FLAG_FRONT_MERGE (1U << 2)

>>>>>>> master
enum fs_config_key {
    CFG_TARGET_PID = 0,
    CFG_TARGET_DEV = 1,
    CFG_DIRTY_MAP_SIZE = 2,
    CFG_MAX,
};

#endif /* __FS_OBSERVER_USER_H */
