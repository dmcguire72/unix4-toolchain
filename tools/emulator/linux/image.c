#include "pdp11.h"
#include "jail.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>

int load_image(const char *path, int argc, char **argv)
{
	FILE *f;
	struct stat st;

	char real[PATH_MAX * 2];

	snprintf(real, sizeof real, "%s", path);
	if (jail_follow(real, sizeof real) || stat(real, &st) < 0) {
		load_errno = (errno == ENOENT || errno == ENAMETOOLONG) ? V4_ENOENT :
		             (errno == ENOTDIR) ? V4_ENOTDIR : V4_EACCES;
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		load_errno = V4_EACCES;
		return -1;
	}
	f = fopen(real, "rb");
	if (!f) {
		load_errno = V4_EACCES;
		return -1;
	}
	return load_image_fp(f, path, argc, argv);
}
