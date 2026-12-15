#include "pdp11.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct tm *v4_gmtime_r(const time_t *t, struct tm *out)
{
	return gmtime_r(t, out);
}

int v4_tzabbr(time_t t, char *out, size_t n)
{
	struct tm tm;

	if (!localtime_r(&t, &tm))
		return -1;
	if (strlen(tm.tm_zone) <= 3)
		snprintf(out, n, "%s", tm.tm_zone);
	else
		snprintf(out, n, "%c%02d", tm.tm_gmtoff < 0 ? '-' : '+',
		    (int)(labs(tm.tm_gmtoff) / 3600 % 100));
	return 0;
}

int v4_trace_open(const char *path, int truncate)
{
	return open(path, O_WRONLY | O_CREAT | O_APPEND | (truncate ? O_TRUNC : 0), 0644);
}

void v4_trace_write(int fd, const void *buf, size_t n)
{
	if (write(fd, buf, n) < 0) { }
}
