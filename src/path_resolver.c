#include "path_resolver.h"

#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define MAX_ENTRIES 4096
#define PATH_BUF_SIZE 512

struct path_entry {
    uint32_t dev;
    uint64_t ino;
    char     path[PATH_BUF_SIZE];
    uint64_t last_access;
};

struct path_resolver {
    struct path_entry *entries;
    size_t             count;
    size_t             capacity;
    uint64_t           last_scan_ns;
    uint32_t           last_scan_pid;
};

struct path_resolver *path_resolver_create(void)
{
    struct path_resolver *pr;

    pr = calloc(1, sizeof(*pr));
    if (!pr)
        return NULL;

    pr->capacity = MAX_ENTRIES;
    pr->entries  = calloc(pr->capacity, sizeof(*pr->entries));
    if (!pr->entries) {
        free(pr);
        return NULL;
    }

    pr->count = 0;
    return pr;
}

void path_resolver_destroy(struct path_resolver *pr)
{
    if (!pr)
        return;
    free(pr->entries);
    free(pr);
}

static uint64_t g_access_counter;

static struct path_entry *path_resolver_find_evict(struct path_resolver *pr)
{
    uint64_t oldest = UINT64_MAX;
    size_t idx = 0;

    for (size_t i = 0; i < pr->count; i++) {
        if (pr->entries[i].last_access < oldest) {
            oldest = pr->entries[i].last_access;
            idx = i;
        }
    }
    return &pr->entries[idx];
}

static void path_resolver_add(struct path_resolver *pr, uint32_t dev,
                              uint64_t ino, const char *path)
{
    struct path_entry *e;

    /* Check for duplicate */
    for (size_t i = 0; i < pr->count; i++) {
        if (pr->entries[i].dev == dev && pr->entries[i].ino == ino) {
            /* Update existing entry */
            snprintf(pr->entries[i].path, sizeof(pr->entries[i].path),
                     "%s", path);
            return;
        }
    }

    if (pr->count >= pr->capacity) {
        e = path_resolver_find_evict(pr);
    } else {
        e = &pr->entries[pr->count++];
    }
    e->dev = dev;
    e->ino = ino;
    snprintf(e->path, sizeof(e->path), "%s", path);
}

void path_resolver_scan_pid(struct path_resolver *pr, uint32_t pid)
{
    char fd_dir[PATH_MAX];
    DIR *dir;
    struct dirent *dent;

    snprintf(fd_dir, sizeof(fd_dir), "/proc/%u/fd", pid);
    dir = opendir(fd_dir);
    if (!dir)
        return;

    size_t fd_dir_len = strlen(fd_dir);

    while ((dent = readdir(dir)) != NULL) {
        char link_target[PATH_BUF_SIZE];
        char fd_path[PATH_MAX];
        struct stat st;
        ssize_t len;

        if (fd_dir_len + 1 + strlen(dent->d_name) >= (size_t)PATH_MAX)
            continue;

        snprintf(fd_path, sizeof(fd_path), "%s/%s", fd_dir, dent->d_name);

        if (stat(fd_path, &st) != 0)
            continue;

        /* Only care about regular files */
        if (!S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode))
            continue;

        len = readlink(fd_path, link_target, sizeof(link_target) - 1);
        if (len < 0)
            continue;
        link_target[len] = '\0';

        /* Skip non-file paths (pipes, sockets, etc.) */
        if (link_target[0] != '/')
            continue;

        /* Use stat on the actual link target to get dev/ino of the file */
        struct stat target_st;
        if (stat(link_target, &target_st) != 0)
            continue;

        path_resolver_add(pr, (uint32_t)target_st.st_dev,
                          (uint64_t)target_st.st_ino, link_target);
    }

    closedir(dir);
}

bool path_resolver_should_scan(struct path_resolver *pr, uint32_t pid)
{
    if (!pr)
        return false;

    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;

    /* Throttle: at most one scan per 100ms for the same PID */
    if (pr->last_scan_pid == pid && (now_ns - pr->last_scan_ns) < 100000000ULL)
        return false;

    pr->last_scan_ns = now_ns;
    pr->last_scan_pid = pid;
    return true;
}

const char *path_resolver_lookup(struct path_resolver *pr, uint32_t dev,
                                 uint64_t ino)
{
    if (!pr)
        return NULL;

    for (size_t i = 0; i < pr->count; i++) {
        if (pr->entries[i].dev == dev && pr->entries[i].ino == ino) {
            pr->entries[i].last_access = ++g_access_counter;
            return pr->entries[i].path;
        }
    }

    return NULL;
}
