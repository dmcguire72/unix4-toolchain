#ifndef V4_PLATFORM_H
#define V4_PLATFORM_H

#include <stddef.h>
#include <wchar.h>

#define V4_PROG "v4win"

typedef long v4_sigflag_t;

int  load_image(const wchar_t *hpath, int argc, char **argv);
int  dump_write(int gsig);

#endif
