#include "win.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct tm *v4_gmtime_r(const time_t *t, struct tm *out)
{
	__time64_t tt = *t;

	return _gmtime64_s(out, &tt) == 0 ? out : NULL;
}

long v4_gmtoff(time_t t)
{
	__time64_t tt = t;
	struct tm lt;

	if (_localtime64_s(&lt, &tt) != 0)
		return 0;
	return (long)(_mkgmtime64(&lt) - tt);
}

int v4_tzabbr(time_t t, char *out, size_t n)
{
	TIME_ZONE_INFORMATION tzi;
	DWORD r = GetTimeZoneInformation(&tzi);
	const WCHAR *nm = (r == TIME_ZONE_ID_DAYLIGHT) ? tzi.DaylightName : tzi.StandardName;
	char ab[8];
	size_t k = 0;
	int word = 1;
	long off = v4_gmtoff(t);

	for (; *nm && k < sizeof ab - 1; nm++) {
		if (*nm == L' ') { word = 1; continue; }
		if (word && *nm >= L'A' && *nm <= L'Z') ab[k++] = (char)*nm;
		else if (word) { k = sizeof ab; break; }
		word = 0;
	}
	if (r != TIME_ZONE_ID_INVALID && k >= 2 && k <= 3) {
		ab[k] = 0;
		snprintf(out, n, "%s", ab);
		return 0;
	}
	snprintf(out, n, "%c%02d", off < 0 ? '-' : '+', (int)(labs(off) / 3600 % 100));
	return 0;
}

int v4_trace_open(const char *path, int truncate)
{
	wchar_t w[1024];

	if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 1024))
		return -1;
	return _wopen(w, _O_WRONLY | _O_CREAT | _O_APPEND | (truncate ? _O_TRUNC : 0) |
	              _O_BINARY | _O_NOINHERIT, _S_IREAD | _S_IWRITE);
}

void v4_trace_write(int fd, const void *buf, size_t n)
{
	if (_write(fd, buf, (unsigned)n) < 0) { }
}
