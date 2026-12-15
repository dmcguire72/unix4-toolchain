#ifndef V4_PLATFORM_H
#define V4_PLATFORM_H

#include <stdint.h>
#include <signal.h>

#define V4_PROG "v4linux"

typedef sig_atomic_t v4_sigflag_t;

extern const char *root;
extern int fdtab[16];

int  load_image(const char *path, int argc, char **argv);
int  exec_host_program(const char *path, char **argv);
void mappath(uint16_t a, char *out);

int  guest_to_host_sig(int g);
int  host_to_guest_sig(int h);

int  dump_write(int gsig);

#endif
