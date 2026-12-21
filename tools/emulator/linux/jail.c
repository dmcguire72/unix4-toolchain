#define _GNU_SOURCE
#include "pdp11.h"
#include "jail.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/openat2.h>

static int rootfd = -1;
static int *pins;
static int npins, pin_cap;

static int open_in_root(const char *rel, int flags)
{
	struct open_how how;
	int fd, tries = 0;

	memset(&how, 0, sizeof how);
	how.flags = flags | O_CLOEXEC;
	how.resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS | RESOLVE_NO_XDEV;
	do
		fd = syscall(SYS_openat2, rootfd, rel, &how, sizeof how);
	while (fd < 0 && errno == EAGAIN && ++tries < 128);
	return fd;
}

int jail_init(void)
{
	int fd;

	rootfd = open(root, O_PATH | O_DIRECTORY | O_CLOEXEC);
	if (rootfd < 0) return -1;
	fd = open_in_root(".", O_PATH);
	if (fd < 0) return -1;
	close(fd);
	return access("/proc/self/fd", X_OK);
}

static const char *relative(const char *path)
{
	size_t n = strcmp(root, "/") ? strlen(root) : 0;

	if (!*path) { errno = ENOENT; return NULL; }
	if (strncmp(path, root, n) || (path[n] && path[n] != '/')) {
		errno = EACCES;
		return NULL;
	}
	path += n;
	while (*path == '/') path++;
	return *path ? path : ".";
}

static int pin(const char *rel, int flags)
{
	int fd;
	if (npins >= pin_cap) {
		int ncap;
		int *np;
		if (pin_cap > INT_MAX / 2) { errno = EMFILE; return -1; }
		ncap = pin_cap ? pin_cap * 2 : 32;
		np = realloc(pins, (size_t)ncap * sizeof *pins);
		if (!np) { errno = ENOMEM; return -1; }
		pins = np;
		pin_cap = ncap;
	}
	fd = open_in_root(rel, flags);
	if (fd >= 0) pins[npins++] = fd;
	return fd;
}

int jail_follow(char *path, size_t size)
{
	const char *rel;
	int fd;

	if (host_enabled) return 0;
	if (!(rel = relative(path)) || (fd = pin(rel, O_PATH)) < 0) return -1;
	snprintf(path, size, "/proc/self/fd/%d", fd);
	return 0;
}

int jail_entry(char *path, size_t size)
{
    char dir[PATH_MAX * 2], leaf[PATH_MAX];
    const char *rel, *name;
    char *slash;
    size_t dir_len, leaf_len;
    int fd, n;

    if (host_enabled) return 0;
    if (!(rel = relative(path))) return -1;

    dir_len = strlen(rel);
    if (dir_len >= sizeof dir) { errno = ENAMETOOLONG; return -1; }
    memcpy(dir, rel, dir_len + 1);

    slash = strrchr(dir, '/');
    name = slash ? slash + 1 : dir;
    leaf_len = strlen(name);
    if (leaf_len >= sizeof leaf) { errno = ENAMETOOLONG; return -1; }
    memcpy(leaf, name, leaf_len + 1);

    if (!strcmp(leaf, "..") || !*leaf) { errno = EACCES; return -1; }
    if (slash) *slash = 0;
    else strcpy(dir, ".");

    fd = pin(dir, O_PATH | O_DIRECTORY);
    if (fd < 0) return -1;

    n = snprintf(path, size, "/proc/self/fd/%d/%s", fd, leaf);
    if (n < 0 || (size_t)n >= size) { errno = ENAMETOOLONG; return -1; }
    return 0;
}

void jail_release(void)
{
	int e = errno;

	while (npins) close(pins[--npins]);
	errno = e;
}
