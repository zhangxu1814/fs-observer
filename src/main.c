#include "bpf_loader.h"
#include "event_handler.h"
#include "fs_observer.h"
#include "fs_observer.skel.h"
#include "path_resolver.h"
#include "stream_output.h"

#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static volatile bool exiting = false;

static void sig_handler(int sig)
{
    (void)sig;
    exiting = true;
}

static struct fs_observer_bpf *g_obj;

struct handle_ctx {
    struct path_resolver *pr;
    uint32_t              target_pid;
    int                   event_count;
};

static int handle_event(const struct event *e, void *ctx)
{
    struct handle_ctx *hc = ctx;

    const char *path = path_resolver_lookup(hc->pr, e->dev, e->ino);

    stream_print_event(stdout, e, path);

    /* Periodically rescan the target PID to pick up new files */
    hc->event_count++;
    if (hc->target_pid && (hc->event_count % 100 == 0))
        path_resolver_scan_pid(hc->pr, hc->target_pid);

    return 0;
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "\n"
            "Options:\n"
            "  -p PID   Trace only this PID (0 = all)\n"
            "  -d DEV   Trace only this device (major:minor, e.g. 8:0)\n"
            "  -m SIZE  Dirty page map size (default: 262144)\n"
            "  -h       Show this help\n",
            prog);
}

static uint32_t parse_dev(const char *str)
{
    unsigned int maj, min;
    if (sscanf(str, "%u:%u", &maj, &min) != 2) {
        fprintf(stderr, "Invalid device format: %s (expected major:minor)\n",
                str);
        exit(1);
    }
    return (maj << 20) | (min & ((1 << 20) - 1));
}

int main(int argc, char **argv)
{
    struct bpf_config cfg = {};
    int opt;
    bool pid_set = false;

    memset(&cfg, 0, sizeof(cfg));

    while ((opt = getopt(argc, argv, "p:d:m:h")) != -1) {
        switch (opt) {
        case 'p':
            cfg.target_pid = (uint32_t)atoi(optarg);
            pid_set = true;
            break;
        case 'd':
            cfg.target_dev = parse_dev(optarg);
            break;
        case 'm':
            cfg.dirty_map_size = (uint32_t)atoi(optarg);
            break;
        case 'h':
            usage(argv[0]);
            return 0;
        default:
            usage(argv[0]);
            return 1;
        }
    }

    /* Set up signal handling */
    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);

    /* Load BPF program */
    struct fs_observer_bpf *obj = bpf_load(&cfg);
    if (!obj) {
        fprintf(stderr, "Failed to load BPF program\n");
        return 1;
    }
    g_obj = obj;

    /* Create event handler */
    struct event_handler *eh = event_handler_create(obj);
    if (!eh) {
        fprintf(stderr, "Failed to create event handler\n");
        bpf_destroy(obj);
        return 1;
    }

    /* Create path resolver */
    struct path_resolver *pr = path_resolver_create();
    if (!pr) {
        fprintf(stderr, "Failed to create path resolver\n");
        event_handler_destroy(eh);
        bpf_destroy(obj);
        return 1;
    }

    /* Initial scan of target PID */
    if (pid_set && cfg.target_pid > 0)
        path_resolver_scan_pid(pr, cfg.target_pid);

    /* Print header and enter event loop */
    stream_print_header(stdout);

    struct handle_ctx hc = {
        .pr         = pr,
        .target_pid = cfg.target_pid,
        .event_count = 0,
    };

    while (!exiting) {
        int err = event_handler_poll(eh, handle_event, &hc, 100);
        if (err < 0 && !exiting) {
            /* EINTR is fine, other errors are worth reporting */
            if (err != -EINTR) {
                fprintf(stderr, "Error polling events: %s\n", strerror(-err));
                break;
            }
        }
    }

    /* Cleanup */
    path_resolver_destroy(pr);
    event_handler_destroy(eh);
    bpf_destroy(obj);

    return 0;
}
