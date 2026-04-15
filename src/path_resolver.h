#ifndef __PATH_RESOLVER_H
#define __PATH_RESOLVER_H

#include <stdint.h>

struct path_resolver;

struct path_resolver *path_resolver_create(void);
void path_resolver_destroy(struct path_resolver *pr);
void path_resolver_scan_pid(struct path_resolver *pr, uint32_t pid);
const char *path_resolver_lookup(struct path_resolver *pr, uint32_t dev,
                                 uint64_t ino);

#endif /* __PATH_RESOLVER_H */
