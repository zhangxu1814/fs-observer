#ifndef __STREAM_OUTPUT_H
#define __STREAM_OUTPUT_H

#include "fs_observer.h"
#include <stdio.h>

void stream_print_header(FILE *fp);
void stream_print_event(FILE *fp, const struct event *e, const char *path);

#endif /* __STREAM_OUTPUT_H */
