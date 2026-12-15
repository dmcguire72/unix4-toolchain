#include "win.h"

#include <stdio.h>

int load_image(const wchar_t *hpath, int argc, char **argv)
{
	FILE *f;
	DWORD attr;
	char path[HPATH_UTF8];

	attr = GetFileAttributesW(hpath);
	if (attr == INVALID_FILE_ATTRIBUTES) {
		int e = win_errno(GetLastError());

		load_errno = (e == V4_ENOENT || e == V4_ENOTDIR) ? e : V4_EACCES;
		return -1;
	}
	if (attr & FILE_ATTRIBUTE_DIRECTORY) {
		load_errno = V4_EACCES;
		return -1;
	}
	w_to_utf8(hpath, path, sizeof path);
	f = _wfopen(hpath, L"rb");
	if (!f) {
		load_errno = V4_EACCES;
		return -1;
	}
	return load_image_fp(f, path, argc, argv);
}
