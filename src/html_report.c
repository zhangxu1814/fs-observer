#include "html_report.h"
#include <string.h>
#include <stdlib.h>

void html_report_init(struct html_report *r)
{
    r->count = 0;
}

int html_report_record(struct html_report *r, const struct event *e)
{
    if (r->count >= MAX_EVENTS)
        return -1;
    r->events[r->count] = *e;
    r->count++;
    return 0;
}

static int cmp_by_complete_ts(const void *a, const void *b)
{
    const struct event *ea = a;
    const struct event *eb = b;
    if (ea->complete_ts < eb->complete_ts)
        return -1;
    if (ea->complete_ts > eb->complete_ts)
        return 1;
    return 0;
}

int html_report_write(struct html_report *r, const char *filepath)
{
    FILE *fp = fopen(filepath, "w");
    if (!fp)
        return -1;

    /* Sort events by complete_ts */
    qsort(r->events, r->count, sizeof(struct event), cmp_by_complete_ts);

    /* Find global time range for scaling */
    uint64_t min_ts = UINT64_MAX;
    uint64_t max_ts = 0;
    for (int i = 0; i < r->count; i++) {
        uint64_t start = r->events[i].dirty_ts ? r->events[i].dirty_ts
                                                : r->events[i].submit_ts;
        uint64_t end = r->events[i].complete_ts;
        if (start && start < min_ts)
            min_ts = start;
        if (end > max_ts)
            max_ts = end;
    }
    if (min_ts == UINT64_MAX)
        min_ts = 0;
    uint64_t span = max_ts - min_ts;
    if (span == 0)
        span = 1;

    fprintf(fp,
        "<!DOCTYPE html>\n"
        "<html><head><meta charset=\"utf-8\">\n"
        "<title>fs-observer I/O Waterfall</title>\n"
        "<style>\n"
        "  body { font-family: monospace; margin: 20px; background: #1a1a2e; color: #e0e0e0; }\n"
        "  h1 { color: #90caf9; }\n"
        "  .stats { margin: 10px 0; padding: 10px; background: #16213e; border-radius: 4px; }\n"
        "  .event { display: flex; align-items: center; margin: 1px 0; height: 24px; }\n"
        "  .label { width: 380px; min-width: 380px; font-size: 11px; white-space: nowrap;"
        "           overflow: hidden; text-overflow: ellipsis; padding-right: 8px; }\n"
        "  .bar-container { position: relative; height: 20px; min-width: 1200px; }\n"
        "  .bar { position: absolute; height: 20px; top: 0; }\n"
        "  .cache { background: #4CAF50; border-radius: 3px 0 0 3px; }\n"
        "  .blk { background: #2196F3; border-radius: 0 3px 3px 0; }\n"
        "  .queue { background: #1565C0; }\n"
        "  .device { background: #42A5F5; }\n"
        "  .degraded { opacity: 0.4; }\n"
        "  .bar-label { position: absolute; top: 2px; font-size: 10px; color: #fff;"
        "               white-space: nowrap; pointer-events: none; }\n"
        "  #timeline { overflow-x: auto; overflow-y: auto; max-height: 80vh; }\n"
        "  .legend { margin: 10px 0; padding: 8px; background: #16213e; border-radius: 4px;"
        "            display: inline-block; }\n"
        "  .legend-item { display: inline-block; margin-right: 16px; font-size: 12px; }\n"
        "  .legend-color { display: inline-block; width: 14px; height: 14px;"
        "                  vertical-align: middle; margin-right: 4px; border-radius: 2px; }\n"
        "  .tooltip { display: none; position: fixed; background: #0f3460; border: 1px solid #90caf9;"
        "             padding: 8px; border-radius: 4px; font-size: 11px; z-index: 100;"
        "             pointer-events: none; max-width: 300px; }\n"
        "</style></head>\n"
        "<body>\n"
        "<h1>fs-observer I/O Waterfall</h1>\n"
        "<div class=\"legend\">\n"
        "  <span class=\"legend-item\"><span class=\"legend-color\" style=\"background:#4CAF50\"></span>"
        "Page Cache Residency</span>\n"
        "  <span class=\"legend-item\"><span class=\"legend-color\" style=\"background:#2196F3\"></span>"
        "Block Layer</span>\n"
        "  <span class=\"legend-item\"><span class=\"legend-color\" style=\"background:#4CAF50;opacity:0.4\"></span>"
        "Degraded (dirty_ts=0)</span>\n"
        "  <span class=\"legend-item\"><span class=\"legend-color\" style=\"background:#1565C0\"></span>"
        "Queue Wait</span>\n"
        "  <span class=\"legend-item\"><span class=\"legend-color\" style=\"background:#42A5F5\"></span>"
        "Device Latency</span>\n"
        "</div>\n"
        "<div class=\"stats\">\n"
        "  <b>Events:</b> %d | <b>Time span:</b> %.3f ms | <b>Scale:</b> %.2f us/px\n"
        "</div>\n"
        "<div id=\"timeline\">\n",
        r->count,
        (double)span / 1000.0,
        (double)span / 1200.0
    );

    /* Timeline width: 1200px represents the full span */
    double px_per_ns = 1200.0 / (double)span;

    for (int i = 0; i < r->count; i++) {
        const struct event *e = &r->events[i];
        int degraded = (e->dirty_ts == 0) ? 1 : 0;
        uint64_t start = e->dirty_ts ? e->dirty_ts : e->submit_ts;
        uint64_t end = e->complete_ts;

        uint64_t cache_ns = 0;
        uint64_t blk_ns = 0;
        if (e->dirty_ts && e->submit_ts > e->dirty_ts) {
            cache_ns = e->submit_ts - e->dirty_ts;
        }
        if (e->complete_ts > e->submit_ts) {
            blk_ns = e->complete_ts - e->submit_ts;
        }
        uint64_t total_ns = end - start;
        if (total_ns == 0)
            total_ns = 1;

        double left_px = (double)(start - min_ts) * px_per_ns;
        double cache_px = (double)cache_ns * px_per_ns;
        double blk_px = (double)blk_ns * px_per_ns;

        if (cache_px < 1.0 && cache_ns > 0)
            cache_px = 1.0;
        if (blk_px < 1.0 && blk_ns > 0)
            blk_px = 1.0;

        const char *deg_class = degraded ? " degraded" : "";

        char flags_label[16] = "";
        if (e->flags & BIO_FLAG_SPLIT)
            strcat(flags_label, " [S]");
        if (e->flags & BIO_FLAG_BACK_MERGE)
            strcat(flags_label, " [B]");
        if (e->flags & BIO_FLAG_FRONT_MERGE)
            strcat(flags_label, " [F]");

        fprintf(fp,
            "  <div class=\"event\" data-idx=\"%d\">\n"
            "    <div class=\"label\">pid=%u sector=%llu bytes=%u lat=%.1fus%s%s</div>\n"
            "    <div class=\"bar-container\">\n",
            i,
            e->pid,
            (unsigned long long)e->sector,
            e->bytes,
            (double)total_ns / 1000.0,
            degraded ? " [DEGRADED]" : "",
            flags_label
        );

        if (cache_px > 0) {
            fprintf(fp,
                "      <div class=\"bar cache%s\" style=\"left:%.1fpx;width:%.1fpx;\"></div>\n",
                deg_class, left_px, cache_px
            );
        }

        /* Queue wait bar (dark blue) — submit to issue */
        uint64_t queue_ns = 0;
        if (e->issue_ts > 0 && e->issue_ts >= e->submit_ts
            && e->complete_ts >= e->issue_ts) {
            queue_ns = e->issue_ts - e->submit_ts;
        }
        uint64_t dev_ns = 0;
        if (e->issue_ts > 0 && e->issue_ts >= e->submit_ts
            && e->complete_ts >= e->issue_ts) {
            dev_ns = e->complete_ts - e->issue_ts;
        } else {
            dev_ns = e->complete_ts - e->submit_ts;
        }

        double queue_px = (double)queue_ns * px_per_ns;
        double dev_px   = (double)dev_ns * px_per_ns;
        if (queue_px < 1.0 && queue_ns > 0) queue_px = 1.0;
        if (dev_px < 1.0 && dev_ns > 0) dev_px = 1.0;

        double queue_left = left_px + cache_px;
        if (queue_px > 0) {
            fprintf(fp,
                "      <div class=\"bar queue%s\" style=\"left:%.1fpx;width:%.1fpx;\"></div>\n",
                deg_class, queue_left, queue_px
            );
        }

        double dev_left = queue_left + queue_px;
        if (dev_px > 0) {
            fprintf(fp,
                "      <div class=\"bar device%s\" style=\"left:%.1fpx;width:%.1fpx;\"></div>\n",
                deg_class, dev_left, dev_px
            );
        }

        /* Label on the bar */
        double label_left = left_px + cache_px + queue_px + dev_px + 4;
        fprintf(fp,
            "      <span class=\"bar-label\" style=\"left:%.1fpx;\">%.1f us</span>\n"
            "    </div>\n"
            "  </div>\n",
            label_left,
            (double)total_ns / 1000.0
        );
    }

    fprintf(fp,
        "</div>\n"
        "<div id=\"tooltip\" class=\"tooltip\"></div>\n"
        "<script>\n"
        "var eventsData = [\n"
    );

    /* Emit JSON data for tooltip interactions */
    for (int i = 0; i < r->count; i++) {
        const struct event *e = &r->events[i];
        uint64_t cache_ns = 0;
        uint64_t blk_ns = 0;
        if (e->dirty_ts && e->submit_ts > e->dirty_ts)
            cache_ns = e->submit_ts - e->dirty_ts;
        if (e->complete_ts > e->submit_ts)
            blk_ns = e->complete_ts - e->submit_ts;

        uint64_t queue_ns2 = 0, dev_ns2 = 0;
        if (e->issue_ts > 0 && e->issue_ts >= e->submit_ts
            && e->complete_ts >= e->issue_ts) {
            queue_ns2 = e->issue_ts - e->submit_ts;
            dev_ns2   = e->complete_ts - e->issue_ts;
        } else {
            dev_ns2 = e->complete_ts - e->submit_ts;
        }

        fprintf(fp,
            "{\"pid\":%u,\"dev\":%u,\"ino\":%llu,\"sector\":%llu,"
            "\"bytes\":%u,\"dirty_ts\":%llu,\"submit_ts\":%llu,"
            "\"issue_ts\":%llu,"
            "\"complete_ts\":%llu,\"error\":%d,"
            "\"cache_us\":%.1f,\"blk_us\":%.1f,"
            "\"queue_us\":%.1f,"
            "\"dev_us\":%.1f,"
            "\"flags\":%u}%s\n",
            e->pid,
            e->dev,
            (unsigned long long)e->ino,
            (unsigned long long)e->sector,
            e->bytes,
            (unsigned long long)e->dirty_ts,
            (unsigned long long)e->submit_ts,
            (unsigned long long)e->issue_ts,
            (unsigned long long)e->complete_ts,
            e->error,
            (double)cache_ns / 1000.0,
            (double)blk_ns / 1000.0,
            (double)queue_ns2 / 1000.0,
            (double)dev_ns2 / 1000.0,
            e->flags,
            (i < r->count - 1) ? "," : ""
        );
    }

    fprintf(fp,
        "];\n"
        "\n"
        "/* Tooltip on hover */\n"
        "var tooltip = document.getElementById('tooltip');\n"
        "document.getElementById('timeline').addEventListener('mouseover', function(ev) {\n"
        "  var row = ev.target.closest('.event');\n"
        "  if (!row) { tooltip.style.display = 'none'; return; }\n"
        "  var idx = parseInt(row.getAttribute('data-idx'));\n"
        "  var d = eventsData[idx];\n"
        "  if (!d) return;\n"
        "  tooltip.textContent = 'PID: ' + d.pid"
        "    + '  Dev: ' + d.dev"
        "    + '  Inode: ' + d.ino"
        "    + '  Sector: ' + d.sector"
        "    + '  Bytes: ' + d.bytes"
        "    + '  Cache: ' + d.cache_us.toFixed(1) + ' us'"
        "    + '  Block: ' + d.blk_us.toFixed(1) + ' us'"
        "    + '  Error: ' + d.error;\n"
        "  tooltip.style.display = 'block';\n"
        "  tooltip.style.left = (ev.clientX + 12) + 'px';\n"
        "  tooltip.style.top = (ev.clientY + 12) + 'px';\n"
        "});\n"
        "document.getElementById('timeline').addEventListener('mouseout', function() {\n"
        "  tooltip.style.display = 'none';\n"
        "});\n"
        "document.getElementById('timeline').addEventListener('mousemove', function(ev) {\n"
        "  tooltip.style.left = (ev.clientX + 12) + 'px';\n"
        "  tooltip.style.top = (ev.clientY + 12) + 'px';\n"
        "});\n"
        "</script>\n"
        "</body></html>\n"
    );

    fclose(fp);
    return 0;
}
