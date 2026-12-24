#include "win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define V4_FIXED_OFFSET (-4 * 3600)

long time_shift = 883612800L;
long time_off;
int  tz_comp = 1;

uint8_t g_uid, g_ruid, g_gid, g_rgid, g_nice;
int opt_uid = -1;

int win_errno(DWORD e)
{
	switch (e) {
	case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME:
	case ERROR_BAD_PATHNAME: case ERROR_INVALID_DRIVE: case ERROR_BAD_NETPATH:
	case ERROR_BAD_NET_NAME: case ERROR_FILENAME_EXCED_RANGE:
	case ERROR_INVALID_REPARSE_DATA:
		return V4_ENOENT;
	case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION:
	case ERROR_PRIVILEGE_NOT_HELD: case ERROR_NETWORK_ACCESS_DENIED:
		return V4_EACCES;
	case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS:
		return V4_EEXIST;
	case ERROR_DIR_NOT_EMPTY: return V4_EBUSY;
	case ERROR_NOT_SAME_DEVICE: return V4_EXDEV;
	case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return V4_ENOSPC;
	case ERROR_WRITE_PROTECT: return V4_EROFS;
	case ERROR_TOO_MANY_OPEN_FILES: return V4_ENFILE;
	case ERROR_INVALID_HANDLE: return V4_EBADF;
	case ERROR_BAD_EXE_FORMAT: case ERROR_EXE_MACHINE_TYPE_MISMATCH:
	case ERROR_INVALID_EXE_SIGNATURE: case ERROR_BAD_FORMAT:
		return V4_ENOEXEC;
	case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: return V4_ENOMEM;
	case ERROR_DIRECTORY: return V4_ENOTDIR;
	case ERROR_NEGATIVE_SEEK: case ERROR_INVALID_PARAMETER: return V4_EINVAL;
	case ERROR_NOT_READY: case ERROR_NO_MEDIA_IN_DRIVE: return V4_ENXIO;
	default: return V4_EIO;
	}
}

V4_NORETURN void v4_exit(int code)
{
	fflush(NULL);
	ExitProcess((UINT)code);
}

static inline void seterr(int e) { fC = 1; R[0] = (uint16_t)e; }
static inline void werr(void) { seterr(win_errno(GetLastError())); }
static inline int suser(void)
{
	if (g_uid == 0) return 1;
	seterr(V4_EPERM);
	return 0;
}

void time_init(void)
{
	char *e = getenv("V4WIN_TIME_SHIFT_YEARS");

	if (e) time_shift = (long)(atof(e) * 31556952.0);
	e = getenv("V4WIN_TZ");
	if (e && !strcmp(e, "0")) tz_comp = 0;
	_tzset();
	time_off = 0;
}

long guest_time_shift(void) { return time_shift; }

static long tz_compensation(int64_t t)
{
	if (!tz_comp) return 0;
	return v4_gmtoff((time_t)t) - V4_FIXED_OFFSET;
}

uint32_t h2g_time(int64_t t)
{
	return (uint32_t)(t - time_shift + tz_compensation(t));
}

uint32_t guest_now(void)
{
	return h2g_time(time(NULL)) + (uint32_t)time_off;
}

uint16_t cur_gpid(void) { return my_gpid; }
uint16_t cur_gppid(void) { return par_gpid; }

static int is_elevated(void)
{
	HANDLE t;
	TOKEN_ELEVATION e;
	DWORD n;
	int r = 0;

	if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) {
		if (GetTokenInformation(t, TokenElevation, &e, sizeof e, &n))
			r = e.TokenIsElevated != 0;
		CloseHandle(t);
	}
	return r;
}

void syscalls_init(void)
{
	char *e = getenv("V4WIN_UID");
	DWORD pid = GetCurrentProcessId();
	int uid = opt_uid >= 0 ? opt_uid : e ? atoi(e) : is_elevated() ? 0 : 1;

	time_init();
	my_gpid = (pid > 1 && pid <= 65535) ? (uint16_t)pid : 1;
	par_gpid = 0;
	par_hpid = 0;
	g_uid = g_ruid = (uint8_t)uid;
	g_gid = g_rgid = (uint8_t)(uid ? uid : 0);
}

static void put16(uint16_t base, int off, uint16_t v)
{
	mem_u_put16((uint16_t)(base + off), v);
}

static uint16_t get16(uint16_t a)
{
	if ((a & 1) || !mem_u_ok(a, 2, 0))
		return 0177777;
	return (uint16_t)(mem[a] | (mem[a + 1] << 8));
}

static void putstat(uint16_t ub, const struct vstat *st)
{
	uint32_t at = h2g_time(st->atime), mt = h2g_time(st->mtime);
	uint8_t sb[36] = {0};
	int i;

#define SB16(o, v) (sb[o] = (uint8_t)(v), sb[(o) + 1] = (uint8_t)((v) >> 8))
	SB16(0, st->dev);
	SB16(2, st->ino);
	SB16(4, st->mode);
	sb[6] = st->nlink;
	sb[7] = st->uid;
	sb[8] = st->gid;
	sb[9] = (uint8_t)(st->size >> 16);
	SB16(10, st->size & 0xffff);
	if (st->mode & 020000) SB16(12, st->rdev);
	SB16(28, at >> 16);
	SB16(30, at & 0xffff);
	SB16(32, mt >> 16);
	SB16(34, mt & 0xffff);
#undef SB16
	for (i = 0; i < 36; i += 2)
		put16(ub, i, (uint16_t)(sb[i] | (sb[i + 1] << 8)));
}

static inline void sys_nosys(void)
{
	if (sigtab[V4_SIGSYS] & 1) { seterr(V4_ENOSYS); return; }
	trap_sig(V4_SIGSYS);
}

static inline void sys_efault(void)
{
	if (sigtab[V4_SIGSYS] & 1) { seterr(V4_EFAULT); return; }
	trap_sig(V4_SIGSYS);
}

static inline int path_args_bad(int n, const uint16_t *a)
{
	switch (n) {
	case V4_OPEN: case V4_CREAT: case V4_UNLINK: case V4_EXEC:
	case V4_CHDIR: case V4_MKNOD: case V4_CHMOD: case V4_CHOWN:
	case V4_STAT: case V4_UMOUNT:
		return !mem_u_str_ok(a[0]);
	case V4_LINK: case V4_MOUNT:
		return !mem_u_str_ok(a[0]) || !mem_u_str_ok(a[1]);
	}
	return 0;
}

static int is_utmp(const char *g)
{
	return !strcmp(g, "/tmp/utmp");
}

static struct gfile *utmp_file(void)
{
	struct gfile *f = gf_new(GF_MEM);
	char user[64] = "user";
	uint32_t t;
	FILETIME c, e, k, u;
	uint8_t *p;

	if (!f) return NULL;
	if (host_enabled)
		GetEnvironmentVariableA("USERNAME", user, sizeof user);
	f->buf = calloc(1, 16);
	if (!f->buf) { free(f); return NULL; }
	f->len = 16;
	p = f->buf;
	{
		size_t i;

		for (i = 0; i < 8 && user[i]; i++)
			p[i] = (uint8_t)(user[i] >= 'A' && user[i] <= 'Z' ? user[i] + 32 : user[i]);
	}
	p[8] = '0';
	GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
	t = h2g_time(filetime_to_unix(&c));
	p[10] = (t >> 16) & 0xff;
	p[11] = (t >> 24) & 0xff;
	p[12] = t & 0xff;
	p[13] = (t >> 8) & 0xff;
	f->rd = 1;
	memset(&f->st, 0, sizeof f->st);
	f->st.nlink = 1;
	f->st.uid = g_ruid;
	f->st.gid = g_rgid;
	f->st.size = 16;
	f->st.atime = f->st.mtime = time(NULL);
	f->st.mode = 0100644;
	return f;
}

static SECURITY_ATTRIBUTES inh_sa = { sizeof(SECURITY_ATTRIBUTES), NULL, TRUE };
#define SHARE_ALL (FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE)

static struct gfile *file_from_handle(HANDLE h, int rd, int wr)
{
	struct gfile *f = gf_new(GF_FILE);

	if (!f) { CloseHandle(h); return NULL; }
	f->h = h;
	f->rd = rd;
	f->wr = wr;
	return f;
}

static int install_or_fail(struct gfile *f)
{
	int fd;

	if (!f) { seterr(V4_ENOMEM); return -1; }
	fd = gf_install(f);
	if (fd < 0) {
		gf_unref(f);
		seterr(V4_EMFILE);
		return -1;
	}
	R[0] = (uint16_t)fd;
	return fd;
}

static struct gfile *dir_file(const char *g)
{
	struct gfile *f = gf_new(GF_MEM);
	int r;

	if (!f) return NULL;
	r = dir_snapshot(g, &f->buf, &f->len);
	if (r) { free(f); seterr(r); return (struct gfile *)-1; }
	f->rd = 1;
	vstat_path(g, &f->st);
	f->st.size = f->len;
	return f;
}

static int del_file(const wchar_t *h)
{
	struct { DWORD Flags; } di = { 0x1 | 0x2 | 0x10 };
	HANDLE f = CreateFileW(h, DELETE, SHARE_ALL, NULL, OPEN_EXISTING,
			       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, NULL);
	DWORD a;

	if (f != INVALID_HANDLE_VALUE) {
		BOOL ok = SetFileInformationByHandle(f, (FILE_INFO_BY_HANDLE_CLASS)21, &di, sizeof di);

		CloseHandle(f);
		if (ok) return 0;
	}
	a = GetFileAttributesW(h);
	if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_READONLY))
		SetFileAttributesW(h, a & ~FILE_ATTRIBUTE_READONLY);
	if (DeleteFileW(h)) return 0;
	return win_errno(GetLastError());
}

static int ends_dot(const char *p)
{
	size_t n = strlen(p);

	return !strcmp(p, ".") || !strcmp(p, "..") ||
	       (n >= 2 && !strcmp(p + n - 2, "/.")) ||
	       (n >= 3 && !strcmp(p + n - 3, "/.."));
}

static void raw_guest(uint16_t a, char *out)
{
	guest_str(a, out, GPATH_MAX);
}

static int sys_exec(uint16_t *a)
{
	char *av[260] = {0};
	static char strs[640];
	int na = 0, nc = 0, i;
	uint16_t ap = a[1], s;
	char orig[GPATH_MAX], g[GPATH_MAX];
	wchar_t h[HPATH_MAX];
	int k;

	raw_guest(a[0], orig);
	while ((s = get16(ap)) != 0) {
		if (s == 0177777) { sys_efault(); return -1; }
		av[na++] = strs + nc;
		for (;;) {
			char c;
			if (!mem_u_ok(s, 1, 0)) { sys_efault(); return -1; }
			c = (char)mem[s++];
			if (nc > V4_MAX_ARGS_LEN) { seterr(V4_E2BIG); return -1; }
			strs[nc++] = c;
			if (!c) break;
		}
		ap += 2;
		if (na >= 259) { seterr(V4_E2BIG); return -1; }
	}
	if (stop_at_exec) {
		printf("EXEC %s", orig);
		for (i = 0; i < na; i++) printf(" %s", av[i]);
		printf("\n");
		fflush(stdout);
		ExitProcess(0);
	}
	if (gpath_abs(orig, g) < 0) { seterr(V4_ENOENT); return -1; }
	k = gpath_map(g, h);
	if (k < 0) { seterr(-k); return -1; }
	if (k == HK_REAL && load_image(h, na, av) == 0) {
		tnote("image replaced; signals reset, FP state cleared");
		return 0;
	}
	if (k != HK_REAL) load_errno = V4_EACCES;
	if (load_errno == V4_ENOEXEC || load_errno == V4_ENOENT) {
		static const char *gdirs[] = { "/bin/", "/usr/bin/" };
		if (!strchr(orig, '/')) {
			char cand[GPATH_MAX];
			wchar_t hc[HPATH_MAX];
			for (i = 0; i < 2; i++) {
				snprintf(cand, sizeof cand, "%s%s", gdirs[i], orig);
				if (gpath_map(cand, hc) == HK_REAL && load_image(hc, na, av) == 0) {
					tnote("bare name resolved to guest %s%s", gdirs[i], orig);
					return 0;
				}
			}
		}
		if (!host_enabled) { seterr(load_errno); return -1; }
		if (trace & TR_SYS)
			tr_line("exec: %s not a V4 binary, handing to host", orig);
		{
			wchar_t found[HPATH_MAX];
			const wchar_t *prog = NULL;
			int e;
			if (k == HK_REAL && load_errno == V4_ENOEXEC) prog = h;
			else if (!strchr(orig, '/') && host_search(orig, found) == 0) prog = found;
			else if (k == HK_REAL && GetFileAttributesW(h) != INVALID_FILE_ATTRIBUTES) prog = h;
			if (!prog) { seterr(V4_ENOENT); return -1; }
			if (na > 0) av[0] = strs;
			e = host_spawn_and_exit(prog, av, na);
			seterr(e);
			return -1;
		}
	}
	seterr(load_errno);
	return -1;
}

static void do_sys(int n, uint16_t *a)
{
	char g[GPATH_MAX];
	wchar_t h[HPATH_MAX];
	int i, r, k;
	struct gfile *f;

	fC = 0;
	if (path_args_bad(n, a)) { sys_efault(); return; }
	switch (n) {
	case V4_NULLSYS:
		return;
	case V4_EXIT:
		throttle_flush();
		v4_exit(R[0] & 0377);
	case V4_FORK:
		r = do_fork();
		if (r) { seterr(r); PC += 2; }
		return;
	case V4_READ:
		if (R[0] >= V4_NOFILE || !gfd[R[0]] || !gfd[R[0]]->rd) { seterr(V4_EBADF); return; }
		if (!mem_u_ok(a[0], a[1], 1)) { sys_efault(); return; }
		r = gf_read(gfd[R[0]], mem + a[0], a[1]);
		if (r == -4) return;
		if (r < 0) seterr(-r); else R[0] = (uint16_t)r;
		return;
	case V4_WRITE:
		if (R[0] >= V4_NOFILE || !gfd[R[0]] || !gfd[R[0]]->wr) { seterr(V4_EBADF); return; }
		if (!mem_u_ok(a[0], a[1], 0)) { sys_efault(); return; }
		r = gf_write(gfd[R[0]], mem + a[0], a[1]);
		if (r == -4) return;
		if (r == -1000) { R[0] = 0; return; }
		if (r < 0) seterr(-r); else R[0] = (uint16_t)r;
		return;
	case V4_OPEN: {
		int m = (a[1] + 1) & 3;
		int rd = (m & 1) != 0, wr = (m & 2) != 0;
		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		if (is_utmp(g) && m == 1) {
			install_or_fail(utmp_file());
			return;
		}
		switch (k) {
		case HK_TTYDEV:
			f = gf_new(GF_CON);
			if (f) { f->rd = rd; f->wr = wr; }
			install_or_fail(f);
			return;
		case HK_NULLDEV: {
			DWORD acc = m == 2 ? GENERIC_WRITE : m == 3 ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ;
			HANDLE hn = CreateFileW(L"NUL", acc, SHARE_ALL,
						&inh_sa, OPEN_EXISTING, 0, NULL);
			if (hn == INVALID_HANDLE_VALUE) { werr(); return; }
			install_or_fail(file_from_handle(hn, rd, wr));
			return;
		}
		case HK_HOSTROOT:
			if (m & 2) { seterr(V4_EISDIR); return; }
			f = dir_file(g);
			if (f == (struct gfile *)-1) return;
			if (f) f->rd = rd;
			install_or_fail(f);
			return;
		}
		{
			DWORD attr = GetFileAttributesW(h), acc;
			HANDLE hf;
			if (attr == INVALID_FILE_ATTRIBUTES) { werr(); return; }
			if (attr & FILE_ATTRIBUTE_DIRECTORY) {
				if (m & 2) { seterr(V4_EISDIR); return; }
				f = dir_file(g);
				if (f == (struct gfile *)-1) return;
				if (f) f->rd = rd;
				install_or_fail(f);
				return;
			}
			acc = m == 2 ? GENERIC_WRITE : m == 3 ? GENERIC_READ | GENERIC_WRITE
			    : GENERIC_READ;
			hf = CreateFileW(h, acc, SHARE_ALL, &inh_sa, OPEN_EXISTING,
					 FILE_ATTRIBUTE_NORMAL, NULL);
			if (hf == INVALID_HANDLE_VALUE) { werr(); return; }
			install_or_fail(file_from_handle(hf, rd, wr));
		}
		return;
	}
	case V4_CREAT: {
		HANDLE hf;
		DWORD attr;
		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		if (k == HK_HOSTROOT) { seterr(V4_EISDIR); return; }
		if (k == HK_TTYDEV) {
			f = gf_new(GF_CON);
			if (f) f->wr = 1;
			install_or_fail(f);
			return;
		}
		if (k == HK_NULLDEV) {
			hf = CreateFileW(L"NUL", GENERIC_WRITE, SHARE_ALL,
					 &inh_sa, OPEN_EXISTING, 0, NULL);
			if (hf == INVALID_HANDLE_VALUE) { werr(); return; }
			install_or_fail(file_from_handle(hf, 0, 1));
			return;
		}
		attr = GetFileAttributesW(h);
		if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
			seterr(V4_EISDIR);
			return;
		}
		hf = CreateFileW(h, GENERIC_WRITE, SHARE_ALL, &inh_sa,
				 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
		if (hf == INVALID_HANDLE_VALUE) { werr(); return; }
		if (GetLastError() == ERROR_ALREADY_EXISTS) {
			SetFilePointer(hf, 0, NULL, FILE_BEGIN);
			SetEndOfFile(hf);
		} else if (!(a[1] & 0200)) {
			SetFileAttributesW(h, FILE_ATTRIBUTE_READONLY);
		}
		install_or_fail(file_from_handle(hf, 0, 1));
		return;
	}
	case V4_CLOSE:
		if (R[0] >= V4_NOFILE || !gfd[R[0]]) { seterr(V4_EBADF); return; }
		gf_unref(gfd[R[0]]);
		gfd[R[0]] = NULL;
		return;
	case V4_WAIT: {
		uint16_t gp, st;

		r = do_wait(&gp, &st);
		if (r == -1) return;
		if (r) { seterr(r); return; }
		R[0] = gp;
		R[1] = st;
		return;
	}
	case V4_LINK: {
		char g2[GPATH_MAX], raw[GPATH_MAX];
		wchar_t h2[HPATH_MAX];
		struct vstat st;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		r = guest_path(a[1], g2, h2);
		raw_guest(a[1], raw);
		if (ends_dot(raw)) {
			tnote("no-op: host directories already have . and ..");
			r = vstat_path(g, &st);
			if (r) seterr(r);
			else if (!(st.mode & 040000)) seterr(V4_EPERM);
			return;
		}
		if (r < 0) { seterr(-r); return; }
		if (k != HK_REAL || r != HK_REAL) { seterr(V4_EPERM); return; }
		if (!CreateHardLinkW(h2, h, NULL)) {
			DWORD e = GetLastError();

			if (e == ERROR_NOT_SAME_DEVICE || e == ERROR_INVALID_FUNCTION ||
			    e == ERROR_NOT_SUPPORTED || e == ERROR_INVALID_PARAMETER) {
				tnote("link: not supported here, falling back to copy");
				if (CopyFileW(h, h2, TRUE)) return;
				e = GetLastError();
			}
			seterr(win_errno(e));
		}
		return;
	}
	case V4_UNLINK: {
		char raw[GPATH_MAX];
		DWORD at;

		k = guest_path(a[0], g, h);
		raw_guest(a[0], raw);
		if (ends_dot(raw)) {
			tnote("no-op: rmdir dropping . or ..");
			return;
		}
		if (k < 0) { seterr(-k); return; }
		if (k != HK_REAL) { seterr(V4_EPERM); return; }
		at = GetFileAttributesW(h);
		if (at == INVALID_FILE_ATTRIBUTES) { werr(); return; }
		if (at & FILE_ATTRIBUTE_DIRECTORY) {
			tnote("unlink of a directory translated to rmdir");
			if (!RemoveDirectoryW(h)) werr();
			return;
		}
		r = del_file(h);
		if (r) seterr(r);
		return;
	}
	case V4_EXEC:
		sys_exec(a);
		return;
	case V4_CHDIR: {
		struct vstat st;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		r = vstat_path(g, &st);
		if (r) { seterr(r); return; }
		if (!(st.mode & 040000)) { seterr(V4_ENOTDIR); return; }
		snprintf(g_cwd, sizeof g_cwd, "%s", g);
		return;
	}
	case V4_TIME: {
		uint32_t t = guest_now();

		R[0] = t >> 16;
		R[1] = t & 0xffff;
		return;
	}
	case V4_MKNOD: {
		uint16_t m = a[1];

		if ((m & 060000) != 040000 && !suser()) return;
		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		if (k != HK_REAL) { seterr(V4_EEXIST); return; }
		switch (m & 060000) {
		case 040000:
			tnote("mknod(IFDIR) translated to mkdir");
			if (!CreateDirectoryW(h, NULL)) werr();
			break;
		case 020000: case 060000:
			tnote("device nodes can't exist on a Windows host");
			seterr(V4_ENODEV);
			break;
		default: {
			HANDLE hf = CreateFileW(h, GENERIC_WRITE, SHARE_ALL, NULL, CREATE_NEW,
						FILE_ATTRIBUTE_NORMAL, NULL);

			if (hf == INVALID_HANDLE_VALUE) werr();
			else CloseHandle(hf);
		}
		}
		return;
	}
	case V4_CHMOD: {
		DWORD at;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		if (k != HK_REAL) return;
		at = GetFileAttributesW(h);
		if (at == INVALID_FILE_ATTRIBUTES) { werr(); return; }
		if (at & FILE_ATTRIBUTE_DIRECTORY) return;
		at = (a[1] & 0200) ? at & ~FILE_ATTRIBUTE_READONLY : at | FILE_ATTRIBUTE_READONLY;
		if (at == 0) at = FILE_ATTRIBUTE_NORMAL;
		if (!SetFileAttributesW(h, at)) werr();
		return;
	}
	case V4_CHOWN: {
		struct vstat st;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		r = vstat_path(g, &st);
		if (r) seterr(r);
		tnote("ownership isn't tracked on Windows; chown is a no-op");
		return;
	}
	case V4_BREAK:
		r = mem_sbreak(a[0]);
		if (r) seterr(r);
		return;
	case V4_STAT: {
		struct vstat st;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		if (is_utmp(g)) {
			memset(&st, 0, sizeof st);
			st.nlink = 1; st.uid = g_ruid; st.gid = g_rgid;
			st.size = 16; st.mode = 0100644;
			st.atime = st.mtime = time(NULL);
			putstat(a[1], &st);
			return;
		}
		r = vstat_path(g, &st);
		if (r) { seterr(r); return; }
		putstat(a[1], &st);
		return;
	}
	case V4_SEEK: {
		int16_t w = (int16_t)a[1];
		int64_t off;
		DWORD wh;
		LARGE_INTEGER li, np;
		if (R[0] >= V4_NOFILE || !gfd[R[0]]) { seterr(V4_EBADF); return; }
		f = gfd[R[0]];
		if (w < 0 || w > 5) { seterr(V4_EINVAL); return; }
		off = (w == 0 || w == 3) ? (int64_t)a[0] : (int64_t)(int16_t)a[0];
		if (w > 2) off *= 512;
		if (f->kind == GF_CON) return;
		if (f->kind == GF_PIPE) { seterr(V4_ESPIPE); return; }
		if (f->kind == GF_MEM) {
			int64_t base = (w == 0 || w == 3) ? 0 : (w == 1 || w == 4) ? f->pos : f->len;
			if (base + off < 0) { seterr(V4_EINVAL); return; }
			f->pos = (uint32_t)(base + off);
			return;
		}
		li.QuadPart = off;
		wh = (w == 0 || w == 3) ? FILE_BEGIN : (w == 1 || w == 4) ? FILE_CURRENT : FILE_END;
		if (!SetFilePointerEx(f->h, li, &np, wh))
			werr();
		return;
	}
	case V4_MOUNT: case V4_UMOUNT: {
		struct vstat st;

		k = guest_path(a[0], g, h);
		if (k < 0) { seterr(-k); return; }
		r = vstat_path(g, &st);
		if (r) { seterr(r); return; }
		seterr(V4_ENOTBLK);
		return;
	}
	case V4_SETUID:
		r = R[0] & 0377;
		if (g_ruid == r || suser()) g_uid = g_ruid = (uint8_t)r;
		return;
	case V4_GETUID:
		R[0] = g_uid << 8 | g_ruid;
		return;
	case V4_STIME:
		if (!suser()) return;
		tnote("clock offset kept in the emulator only");
		time_off = (long)((uint32_t)R[0] << 16 | R[1]) - (long)h2g_time(time(NULL));
		return;
	case V4_FSTAT: {
		struct vstat st;

		if (R[0] >= V4_NOFILE || !gfd[R[0]]) { seterr(V4_EBADF); return; }
		f = gfd[R[0]];
		if (f->kind == GF_MEM) {
			st = f->st;
			putstat(a[0], &st);
			return;
		}
		if (f->kind == GF_CON) {
			memset(&st, 0, sizeof st);
			st.nlink = 1; st.uid = g_ruid; st.gid = g_rgid;
			st.mode = 0120620; st.rdev = 0x0100;
			st.atime = st.mtime = time(NULL);
			putstat(a[0], &st);
			return;
		}
		r = vstat_handle(f->h, &st);
		if (r) { seterr(r); return; }
		putstat(a[0], &st);
		return;
	}
	case V4_SMDATE:
		return;
	case V4_STTY: case V4_GTTY:
		if (R[0] >= V4_NOFILE || !gfd[R[0]]) { seterr(V4_EBADF); return; }
		if (gfd[R[0]]->kind != GF_CON) { seterr(V4_ENOTTY); return; }
		if (n == V4_STTY) {
			if ((a[0] & 1) || !mem_u_ok(a[0], 6, 0)) { sys_efault(); return; }
			tnote("flags applied to the Windows console mode (echo/raw/crmod)");
			tty_set(get16((uint16_t)(a[0] + 4)));
		} else {
			if ((a[0] & 1) || !mem_u_ok(a[0], 6, 1)) { sys_efault(); return; }
			put16(a[0], 0, 0);
			put16(a[0], 2, ('@' << 8) | '#');
			put16(a[0], 4, tty_get());
		}
		return;
	case V4_NICE: {
		int v = (int16_t)R[0];
		if (v > 20) v = 20;
		if (v < 0 && !suser()) v = 0;
		g_nice = (uint8_t)(v < 0 ? 0 : v);
		if (v > 0) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
		return;
	}
	case V4_SLEEP:
		wait_interruptible(NULL, 0, (DWORD)R[0] * 1000);
		return;
	case V4_SYNC:
		return;
	case V4_KILL:
		r = do_kill(R[0], a[0]);
		if (r) seterr(r);
		return;
	case V4_GETSWIT:
		R[0] = panel_switches();
		return;
	case V4_DUP:
		if (R[0] >= V4_NOFILE || !gfd[R[0]]) { seterr(V4_EBADF); return; }
		f = gfd[R[0]];
		for (i = 0; i < V4_NOFILE && gfd[i]; i++) ;
		if (i >= V4_NOFILE) { seterr(V4_EMFILE); return; }
		gfd[i] = f;
		f->refs++;
		R[0] = (uint16_t)i;
		return;
	case V4_PIPE: {
		HANDLE pr, pw;
		struct gfile *fr, *fw;
		int fd0, fd1;
		if (!CreatePipe(&pr, &pw, &inh_sa, 0)) { seterr(V4_ENFILE); return; }
		fr = file_from_handle(pr, 1, 0);
		fw = file_from_handle(pw, 0, 1);
		if (!fr || !fw) { gf_unref(fr); gf_unref(fw); seterr(V4_ENOMEM); return; }
		fr->kind = fw->kind = GF_PIPE;
		fd1 = gf_install(fw);
		if (fd1 < 0) { gf_unref(fr); gf_unref(fw); seterr(V4_EMFILE); return; }
		fd0 = gf_install(fr);
		if (fd0 < 0) {
			gf_unref(gfd[fd1]);
			gfd[fd1] = NULL;
			gf_unref(fr);
			seterr(V4_EMFILE);
			return;
		}
		R[0] = (uint16_t)fd0;
		R[1] = (uint16_t)fd1;
		return;
	}
	case V4_TIMES: {
		FILETIME c, e, kt, ut;
		uint64_t ku, kk, cu = child_ticks_user, cs = child_ticks_sys;
		uint32_t utime, stime_;
		GetProcessTimes(GetCurrentProcess(), &c, &e, &kt, &ut);
		ku = ((uint64_t)ut.dwHighDateTime << 32 | ut.dwLowDateTime) * 60 / 10000000;
		kk = ((uint64_t)kt.dwHighDateTime << 32 | kt.dwLowDateTime) * 60 / 10000000;
		utime = (uint32_t)ku;
		stime_ = (uint32_t)kk;
		put16(a[0], 0, utime & 0xffff);
		put16(a[0], 2, stime_ & 0xffff);
		put16(a[0], 4, (cu >> 16) & 0xffff);
		put16(a[0], 6, cu & 0xffff);
		put16(a[0], 8, (cs >> 16) & 0xffff);
		put16(a[0], 10, cs & 0xffff);
		return;
	}
	case V4_PROFIL:
		prof_buf = a[0] & ~1;
		prof_len = a[1];
		prof_off = a[2];
		prof_scale = (a[3] >> 1) & 077777;
		return;
	case V4_SETGID:
		r = R[0] & 0377;
		if (g_rgid == r || suser()) g_gid = g_rgid = (uint8_t)r;
		return;
	case V4_GETGID:
		R[0] = g_gid << 8 | g_rgid;
		return;
	case V4_SIG: {
		int s = a[0];

		if (s <= 0 || s >= V4_NSIG) { seterr(V4_EINVAL); return; }
		R[0] = sigtab[s];
		sigtab[s] = a[1];
		sigtab[V4_SIGKIL] = 0;
		InterlockedAnd(&sig_pending, ~(1L << s));
		return;
	}
	default:
		sys_nosys();
		return;
	}
}

static void hostnote(int n, const uint16_t *a, char *out)
{
	char raw[GPATH_MAX], gabs[GPATH_MAX], hu[HPATH_UTF8];
	wchar_t h[HPATH_MAX];
	int which[2] = { -1, -1 }, k;

	out[0] = 0;
	switch (n) {
	case 5: case 8: case 10: case 11: case 12: case 14: case 15: case 16:
	case 18: case 21: case 22:
		which[0] = 0;
		break;
	case 9:
		which[0] = 0;
		which[1] = 1;
		break;
	}
	if (n == 21) which[1] = 1;
	for (k = 0; k < 2; k++) {
		int hk;

		if (which[k] < 0) continue;
		raw_guest(a[which[k]], raw);
		if (gpath_abs(raw, gabs) < 0) continue;
		hk = gpath_map(gabs, h);
		if (hk != HK_REAL) continue;
		w_to_utf8(h, hu, sizeof hu);
		snprintf(out + strlen(out), 600 - strlen(out), "%shost %s",
			 out[0] ? ", " : "", hu);
	}
}

static void fdnote(int n)
{
	switch (n) {
	case 5: case 8: case 41:
		if (!fC && R[0] < V4_NOFILE && gfd[R[0]])
			tnote("fd %u -> %s", R[0],
			      gfd[R[0]]->kind == GF_MEM ? "synthesised v4 16-byte entries" :
			      gfd[R[0]]->kind == GF_CON ? "console" : "host handle");
		break;
	}
}

void v4sys(int n)
{
	static const int nargs[64] = {
		0,0,0,2,2,2,0,0,2,2,1,2,1,0,3,2,2,1,2,2,0,3,1,0,0,0,0,0,1,0,1,1,
		1,0,0,0,0,1,0,0,0,0,0,1,4,0,0,0,2
	};
	uint16_t a[4] = {0, 0, 0, 0};
	uint16_t r0in = R[0], r1in = R[1];
	char pre[1024] = "", hn[640] = "";
	int i, deferred = 0, traced = trace & TR_SYS;

	if (n == 0) {
		uint16_t t = rdw(PC), ap;
		PC += 2;
		n = get16(t) & 077;
		ap = t + 2;
		for (i = 0; i < nargs[n]; i++) {
			a[i] = get16(ap);
			ap += 2;
		}
	} else {
		for (i = 0; i < nargs[n]; i++) {
			a[i] = rdw(PC);
			PC += 2;
		}
	}
	if (traced) {
		deferred = n == 3 || n == 18 || n == 28 || n == 32 || n == 43;
		trace_note_reset();
		hostnote(n, a, hn);
		if (!deferred) trace_sys_args(n, a, r0in, r1in, pre, sizeof pre);
		if (n == 1) {
			tr_line("exit(%u) = ?", r0in & 0377);
			tr_line("+++ exited with %u +++", r0in & 0377);
		}
	}
	empty_is_cwd = n == V4_OPEN || n == V4_STAT || n == V4_CHDIR ||
	    n == V4_CHMOD || n == V4_CHOWN;
	panel_mode = n == V4_READ || n == V4_WRITE || n == V4_OPEN ||
	    n == V4_WAIT || n == V4_SLEEP ? PANEL_IDLE : PANEL_KERNEL;
	if (panel_mode == PANEL_IDLE) panel_block();
	do_sys(n, a);
	panel_mode = PANEL_USER;
	if (traced) {
		fdnote(n);
		trace_sys_line(n, a, r0in, r1in, pre, hn, deferred);
	}
}
