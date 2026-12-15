#ifndef V4_HOST_H
#define V4_HOST_H

#include <stddef.h>
#include <time.h>

struct tm *v4_gmtime_r(const time_t *t, struct tm *out);

int v4_tzabbr(time_t t, char *out, size_t n);

int v4_trace_open(const char *path, int truncate);
void v4_trace_write(int fd, const void *buf, size_t n);

#endif
