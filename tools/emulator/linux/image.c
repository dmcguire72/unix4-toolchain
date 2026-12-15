#include "pdp11.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

int load_image(const char *path, int argc, char **argv)
{
	FILE *f;
	struct stat st;

	if (stat(path, &st) < 0) {
		load_errno = (errno == ENOENT || errno == ENAMETOOLONG) ? V4_ENOENT :
		             (errno == ENOTDIR) ? V4_ENOTDIR : V4_EACCES;
		return -1;
	}
	if (!S_ISREG(st.st_mode)) {
		load_errno = V4_EACCES;
		return -1;
	}
	f = fopen(path, "rb");
	if (!f) {
		load_errno = V4_EACCES;
		return -1;
	}
	return load_image_fp(f, path, argc, argv);
}
