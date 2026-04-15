#ifndef __HTML_REPORT_H
#define __HTML_REPORT_H

#include "fs_observer.h"
#include <stdio.h>
#include <stdint.h>

#define MAX_EVENTS 65536

struct html_report {
    struct event events[MAX_EVENTS];
    int count;
};

void html_report_init(struct html_report *r);
int html_report_record(struct html_report *r, const struct event *e);
int html_report_write(struct html_report *r, const char *filepath);

#endif
