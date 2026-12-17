#ifndef V4HOST_H
#define V4HOST_H
#ifdef _WIN32

#define V4_PREFIX "v4-"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <direct.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <process.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _MSC_VER
typedef intptr_t ssize_t;
typedef int mode_t;
#pragma comment(lib, "shell32.lib")
#endif
#ifndef S_ISDIR
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#ifndef F_OK
#define F_OK 0
#endif
#undef PATH_MAX
#define PATH_MAX 4096

static inline void
v4_binary_io(void)
{
	_fmode = _O_BINARY;
	_setmode(0, _O_BINARY);
	_setmode(1, _O_BINARY);
	_setmode(2, _O_BINARY);
}

static inline void
v4_slashes(char *p)
{
	for (; *p != '\0'; p++)
		if (*p == '\\')
			*p = '/';
}

static inline const char *
v4_tmpdir(void)
{
	static char dir[MAX_PATH + 1];
	const char *e = getenv("TMPDIR");
	size_t n;

	if (e != NULL && *e != '\0')
		return e;
	n = GetTempPathA(sizeof dir, dir);
	if (n == 0 || n >= sizeof dir)
		return ".";
	v4_slashes(dir);
	if (n > 3 && dir[n - 1] == '/')
		dir[n - 1] = '\0';
	return dir;
}

static inline void
v4_seterrno(void)
{
	switch (GetLastError()) {
	case ERROR_FILE_EXISTS:
	case ERROR_ALREADY_EXISTS:
		errno = EEXIST;
		break;
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
		errno = ENOENT;
		break;
	default:
		errno = EACCES;
	}
}

static inline int
v4_open(const char *path, int flags, ...)
{
	DWORD access = GENERIC_READ, how = OPEN_EXISTING;
	DWORD attr = FILE_ATTRIBUTE_NORMAL;
	HANDLE h;
	int fd;

	if (flags & _O_WRONLY)
		access = GENERIC_WRITE;
	else if (flags & _O_RDWR)
		access = GENERIC_READ | GENERIC_WRITE;
	if (flags & _O_CREAT) {
		va_list ap;
		int mode;

		va_start(ap, flags);
		mode = va_arg(ap, int);
		va_end(ap);
		if (!(mode & 0222))
			attr = FILE_ATTRIBUTE_READONLY;
		how = (flags & _O_EXCL) ? CREATE_NEW :
		    (flags & _O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS;
	} else if (flags & _O_TRUNC)
		how = TRUNCATE_EXISTING;
	h = CreateFileA(path, access,
	    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	    NULL, how, attr, NULL);
	if (h == INVALID_HANDLE_VALUE) {
		v4_seterrno();
		return -1;
	}
	fd = _open_osfhandle((intptr_t)h,
	    _O_BINARY | (flags & (_O_WRONLY | _O_RDWR)));
	if (fd < 0)
		CloseHandle(h);
	return fd;
}

static inline int
v4_unlink(const char *path)
{
	DWORD a = GetFileAttributesA(path);

	if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY))
		SetFileAttributesA(path, a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
	if (DeleteFileA(path))
		return 0;
	v4_seterrno();
	return -1;
}

static inline int
v4_link(const char *from, const char *to)
{
	if (CreateHardLinkA(to, from, NULL) || CopyFileA(from, to, TRUE))
		return 0;
	v4_seterrno();
	return -1;
}

static inline ssize_t
v4_pread(int fd, void *buf, size_t n, long off)
{
	if (_lseek(fd, off, SEEK_SET) < 0)
		return -1;
	return _read(fd, buf, (unsigned)n);
}

static inline ssize_t
v4_pwrite(int fd, const void *buf, size_t n, long off)
{
	if (_lseek(fd, off, SEEK_SET) < 0)
		return -1;
	return _write(fd, buf, (unsigned)n);
}

static inline ssize_t
v4_selfexe(const char *ignored, char *buf, size_t size)
{
	DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)size);
	DWORD i;

	(void)ignored;
	if (n == 0 || n >= size)
		return -1;
	for (i = 0; i < n; i++)
		if (buf[i] == '\\')
			buf[i] = '/';
	return (ssize_t)n;
}

static inline int
v4_syslib(char *dest, size_t size, const char *name)
{
	char exe[PATH_MAX], *sl;

	if (v4_selfexe(NULL, exe, sizeof exe) < 0 ||
	    (sl = strrchr(exe, '/')) == NULL)
		return -1;
	*sl = '\0';
	snprintf(dest, size, "%s/../sys/lib/%s", exe, name);
	return 0;
}

static inline char *
v4_quote(char *o, const char *a)
{
	size_t bs = 0;

	*o++ = '"';
	for (; *a != '\0'; a++) {
		if (*a == '\\')
			bs++;
		else {
			if (*a == '"')
				for (bs++; bs > 0; bs--)
					*o++ = '\\';
			bs = 0;
		}
		*o++ = *a;
	}
	while (bs-- > 0)
		*o++ = '\\';
	*o++ = '"';
	return o;
}

static inline int
v4_run(const char *path, char *const *argv, int search, DWORD *code)
{
	char app[PATH_MAX], *cmd, *o;
	const char *base = path, *p;
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	size_t len = 1;
	BOOL ok;
	int i;

	for (p = path; *p != '\0'; p++)
		if (*p == '/' || *p == '\\')
			base = p + 1;
	snprintf(app, sizeof app, "%s%s", path,
	    strchr(base, '.') != NULL ? "" : ".exe");
	for (i = 0; argv[i] != NULL; i++)
		len += 2 * strlen(argv[i]) + 3;
	if ((cmd = (char *)malloc(len)) == NULL)
		return -1;
	o = cmd;
	for (i = 0; argv[i] != NULL; i++) {
		if (i != 0)
			*o++ = ' ';
		o = v4_quote(o, argv[i]);
	}
	*o = '\0';
	memset(&si, 0, sizeof si);
	si.cb = sizeof si;
	fflush(NULL);
	ok = CreateProcessA(search ? NULL : app, cmd, NULL, NULL, TRUE, 0,
	    NULL, NULL, &si, &pi);
	free(cmd);
	if (!ok)
		return -1;
	WaitForSingleObject(pi.hProcess, INFINITE);
	if (!GetExitCodeProcess(pi.hProcess, code))
		*code = 1;
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return 0;
}

static inline int
v4_exec(const char *path, char *const *argv, int search)
{
	DWORD code;

	if (v4_run(path, argv, search, &code) < 0)
		return -1;
	exit((int)code);
}

static inline char *
v4_mkdtemp(char *tmpl)
{
	size_t n = strlen(tmpl);
	unsigned long seed = GetCurrentProcessId() ^ GetTickCount();
	int tries, i;

	if (n < 6)
		return NULL;
	for (tries = 0; tries < 1000; tries++) {
		unsigned long v = seed + tries * 7919UL;

		for (i = 0; i < 6; i++, v /= 36)
			tmpl[n - 6 + i] =
			    "0123456789abcdefghijklmnopqrstuvwxyz"[v % 36];
		if (_mkdir(tmpl) == 0)
			return tmpl;
		if (errno != EEXIST)
			break;
	}
	return NULL;
}

#define open(...)		v4_open(__VA_ARGS__)
#define unlink(p)		v4_unlink(p)
#define link(a, b)		v4_link(a, b)
#define pread(f, b, n, o)	v4_pread(f, b, n, o)
#define pwrite(f, b, n, o)	v4_pwrite(f, b, n, o)
#define readlink(p, b, n)	v4_selfexe(p, b, n)
#define execv(p, a)		v4_exec(p, a, 0)
#define execvp(p, a)		v4_exec(p, a, 1)
#define mkdtemp(t)		v4_mkdtemp(t)
#define rmdir(p)		_rmdir(p)
#ifdef _MSC_VER
#define umask(m)		_umask(m)
#endif

#endif /* _WIN32 */
#endif
