#include "bpf_loader.h"
#include "event_handler.h"
#include "fs_observer.h"
#include "fs_observer.skel.h"
#include "histogram.h"
#include "html_report.h"
#include "path_resolver.h"
#include "stream_output.h"

#include <getopt.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum output_mode {
    OUTPUT_STREAM,
    OUTPUT_HISTOGRAM,
    OUTPUT_HTML,
};

static volatile bool exiting = false;
static enum output_mode g_output_mode = OUTPUT_STREAM;
static struct histogram *g_hist;
static char *g_html_filepath = NULL;

static void sig_handler(int sig)
{
    (void)sig;
    exiting = true;
}

static struct fs_observer_bpf *g_obj;

struct handle_ctx {
    struct path_resolver *pr;
    struct histogram     *hist;
    struct html_report   *html_rpt;
    enum output_mode      output_mode;
    uint32_t              target_pid;
    int                   event_count;
};

static int handle_event(const struct event *e, void *ctx)
{
    struct handle_ctx *hc = ctx;

    /* Lazy path resolution: try to scan the event's PID if cache miss */
    const char *path = path_resolver_lookup(hc->pr, e->dev, e->ino);
    if (!path && e->pid > 0 && path_resolver_should_scan(hc->pr, e->pid)) {
        path_resolver_scan_pid(hc->pr, e->pid);
        path = path_resolver_lookup(hc->pr, e->dev, e->ino);
    }

    if (hc->output_mode == OUTPUT_HISTOGRAM) {
        histogram_record(hc->hist, e);
    } else if (hc->output_mode == OUTPUT_HTML) {
        html_report_record(hc->html_rpt, e);
    } else {
        stream_print_event(stdout, e, path);
    }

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
            "  -o MODE  Output mode: stream (default), histogram, or html\n"
            "  -f FILE  HTML output file (required with -o html, default: report.html)\n"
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

    memset(&cfg, 0, sizeof(cfg));

    while ((opt = getopt(argc, argv, "p:d:m:o:f:h")) != -1) {
        switch (opt) {
        case 'p':
            cfg.target_pid = (uint32_t)atoi(optarg);
            break;
        case 'd':
            cfg.target_dev = parse_dev(optarg);
            break;
        case 'm':
            cfg.dirty_map_size = (uint32_t)atoi(optarg);
            break;
        case 'o':
            if (strcmp(optarg, "histogram") == 0) {
                g_output_mode = OUTPUT_HISTOGRAM;
            } else if (strcmp(optarg, "stream") == 0) {
                g_output_mode = OUTPUT_STREAM;
            } else if (strcmp(optarg, "html") == 0) {
                g_output_mode = OUTPUT_HTML;
            } else {
                fprintf(stderr, "Unknown output mode: %s "
                        "(use 'stream', 'histogram', or 'html')\n", optarg);
                return 1;
            }
            break;
        case 'f':
            g_html_filepath = optarg;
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
    if (cfg.target_pid > 0)
        path_resolver_scan_pid(pr, cfg.target_pid);

    /* Allocate histogram if in histogram mode */
    struct histogram hist;
    if (g_output_mode == OUTPUT_HISTOGRAM) {
        histogram_init(&hist);
        g_hist = &hist;
    }

    /* Allocate html report if in html mode */
    struct html_report *html_rpt = NULL;
    if (g_output_mode == OUTPUT_HTML) {
        html_rpt = calloc(1, sizeof(struct html_report));
        if (!html_rpt) {
            fprintf(stderr, "Failed to allocate html report\n");
            path_resolver_destroy(pr);
            event_handler_destroy(eh);
            bpf_destroy(obj);
            return 1;
        }
        html_report_init(html_rpt);
        if (!g_html_filepath)
            g_html_filepath = "report.html";
    }

    /* Print header and enter event loop */
    if (g_output_mode == OUTPUT_STREAM)
        stream_print_header(stdout);

    struct handle_ctx hc = {
        .pr          = pr,
        .hist        = &hist,
        .html_rpt    = html_rpt,
        .output_mode = g_output_mode,
        .target_pid  = cfg.target_pid,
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

    /* Print histogram if in histogram mode */
    if (g_output_mode == OUTPUT_HISTOGRAM)
        histogram_print(&hist, stdout);

    /* Write HTML report if in html mode */
    if (g_output_mode == OUTPUT_HTML && html_rpt) {
        int ret = html_report_write(html_rpt, g_html_filepath);
        if (ret == 0)
            fprintf(stderr, "HTML waterfall report written to %s (%d events)\n",
                    g_html_filepath, html_rpt->count);
        else
            fprintf(stderr, "Failed to write HTML report to %s\n",
                    g_html_filepath);
        free(html_rpt);
    }

    /* Cleanup */
    path_resolver_destroy(pr);
    event_handler_destroy(eh);
    bpf_destroy(obj);

    return 0;
}
