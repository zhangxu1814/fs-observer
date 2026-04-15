#include "event_handler.h"
#include "fs_observer.skel.h"

#include <bpf/libbpf.h>
#include <stdlib.h>

struct event_handler {
    struct ring_buffer *rb;
    event_cb_t user_cb;
    void        *user_ctx;
};

static int ringbuf_event_handler(void *ctx, void *data, size_t size)
{
    struct event_handler *h = ctx;

    if (size < sizeof(struct event))
        return 0;

    const struct event *e = data;
    if (h->user_cb)
        h->user_cb(e, h->user_ctx);

    return 0;
}

struct event_handler *event_handler_create(struct fs_observer_bpf *obj)
{
    struct event_handler *h;

    h = calloc(1, sizeof(*h));
    if (!h)
        return NULL;

    h->rb = ring_buffer__new(bpf_map__fd(obj->maps.events),
                             ringbuf_event_handler, h, NULL);
    if (!h->rb) {
        free(h);
        return NULL;
    }

    return h;
}

void event_handler_destroy(struct event_handler *h)
{
    if (!h)
        return;
    ring_buffer__free(h->rb);
    free(h);
}

int event_handler_poll(struct event_handler *h, event_cb_t cb, void *ctx,
                       int timeout_ms)
{
    h->user_cb  = cb;
    h->user_ctx = ctx;
    return ring_buffer__poll(h->rb, timeout_ms);
}
