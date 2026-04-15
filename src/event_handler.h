#ifndef __EVENT_HANDLER_H
#define __EVENT_HANDLER_H

#include "fs_observer.h"
#include <stdint.h>

struct event_handler;
struct fs_observer_bpf;

typedef int (*event_cb_t)(const struct event *e, void *ctx);

struct event_handler *event_handler_create(struct fs_observer_bpf *obj);
void event_handler_destroy(struct event_handler *h);
int event_handler_poll(struct event_handler *h, event_cb_t cb, void *ctx,
                       int timeout_ms);

#endif /* __EVENT_HANDLER_H */
