#define _GNU_SOURCE
#include "pdp11.h"
#include "jail.h"

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <signal.h>
#include <limits.h>
#include <termios.h>
#include <libgen.h>

#include <pwd.h>
#include <utmpx.h>

#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <sys/times.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <linux/memfd.h>

static int hx_saved[V4_NOFILE], hx_src[V4_NOFILE];

#define V4_FIXED_OFFSET (-4 * 3600)
static long time_shift = 883612800L;
static long time_off;
static int tz_comp = 1;

#define TTY_ECHO 010
#define TTY_CRMOD 020
#define TTY_RAW 040

static struct termios tty_orig;
static int tty_saved;
static int tty_fd = -1;

static uint8_t g_uid, g_ruid, g_gid, g_rgid;
static uint8_t g_nice;

#define MAXKIDS 50
static struct { uint16_t g; pid_t h; } kids[MAXKIDS];
static int nkids;
static uint16_t my_gpid, par_gpid, alt_gpid = 30000;
static pid_t par_hpid;

static void v4_alias(const char *name, char out[15])
{
	size_t n = strlen(name), blen, elen = 0, plen;
	const char *dot = strrchr(name, '.');
	uint32_t h = 2166136261u;
	size_t i;
	char ext[5] = "";

	if (n <= 14) {
		memcpy(out, name, n + 1);
		return;
	}
	for (i = 0; i < n; i++) {
		h ^= (unsigned char)name[i];
		h *= 16777619u;
	}
	h &= 0xffffff;
	blen = n;
	if (dot && dot != name) {
		elen = strlen(dot);
		if (elen <= 4) {
			memcpy(ext, dot, elen + 1);
			blen = (size_t)(dot - name);
		} else {
			elen = 0;
		}
	}
	plen = 14 - 1 - 6 - elen;
	if (plen > blen) plen = blen;
	for (i = 0; i < plen; i++) {
		unsigned char c = name[i];
		out[i] = (c > ' ' && c < 0177 && c != '/' && c != '~') ? c : '_';
	}
	snprintf(out + plen, 15 - plen, "~%06x%s", (unsigned)h, ext);
}

static inline int looks_like_alias(const char *c)
{
	const char *t = strchr(c, '~');
	size_t i;

	if (strlen(c) > 14 || !t) return 0;
	for (i = 0; i < 6; i++)
		if (!isxdigit((unsigned char)t[1 + i])) return 0;
	return 1;
}

static void unalias_path(char *path)
{
	char out[PATH_MAX * 2], comp[PATH_MAX];
	const char *p = path;
	size_t o = 0;

	if (*p == '/') { out[o++] = '/'; while (*p == '/') p++; }
	out[o] = 0;
	while (*p) {
		size_t l = strcspn(p, "/");
		struct stat st;

		if (l >= sizeof comp) return;
		memcpy(comp, p, l);
		comp[l] = 0;
		if (l > 14 && !host_enabled) {
			char probe[PATH_MAX * 2];

			snprintf(probe, sizeof probe, "%s%s", out, comp);
			if (jail_entry(probe, sizeof probe) == 0 &&
			    lstat(probe, &st) != 0 && errno == ENOENT)
				comp[14] = 0;
		}
		if (l && looks_like_alias(comp)) {
			char probe[PATH_MAX * 2];

			snprintf(probe, sizeof probe, "%s%s", out, comp);
			if (jail_entry(probe, sizeof probe) == 0 &&
			    lstat(probe, &st) != 0 && errno == ENOENT) {
				char dir[PATH_MAX * 2];

				snprintf(dir, sizeof dir, "%s", o ? out : ".");
				DIR *d = !o || jail_follow(dir, sizeof dir) == 0
					? opendir(dir) : NULL;
				struct dirent *e;
				char al[15];

				if (d) {
					while ((e = readdir(d)) != NULL) {
						if (strlen(e->d_name) <= 14) continue;
						v4_alias(e->d_name, al);
						if (!strcmp(al, comp)) {
							snprintf(comp, sizeof comp, "%s", e->d_name);
							break;
						}
					}
					closedir(d);
				}
			}
		}
		o += snprintf(out + o, sizeof out - o, "%s", comp);
		if (o >= sizeof out - 1) return;
		p += l;
		if (*p == '/') {
			o += snprintf(out + o, sizeof out - o, "/");
			while (*p == '/') p++;
		}
	}
	snprintf(path, PATH_MAX * 2, "%s", out);
}

static inline void time_shift_init(void)
{
	const char *e = getenv("V4LINUX_TIME_SHIFT_YEARS");

	if (e) time_shift = (long)(atof(e) * 31556952.0);
	e = getenv("V4LINUX_TZ");
	if (e && !strcmp(e, "0")) tz_comp = 0;
	tzset();
	time_off = 0;
}

long guest_time_shift(void)
{
	return time_shift;
}

static inline long tz_compensation(time_t t)
{
	struct tm tm;

	if (!tz_comp || !localtime_r(&t, &tm))
		return 0;
	return tm.tm_gmtoff - V4_FIXED_OFFSET;
}

static inline uint32_t h2g_time(time_t t)
{
	return (uint32_t)(t - time_shift + tz_compensation(t));
}

static inline uint32_t guest_now(void)
{
	return h2g_time(time(NULL)) + (uint32_t)time_off;
}

static int empty_is_cwd;

static int is_guest_dir(const char *p)
{
	char tmp[PATH_MAX * 2];
	struct stat st;

	snprintf(tmp, sizeof tmp, "%s", p);
	unalias_path(tmp);
	return jail_follow(tmp, sizeof tmp) == 0 && stat(tmp, &st) == 0 &&
	    S_ISDIR(st.st_mode);
}

static void join_path(char *out, const char *const *stack, int top)
{
	int j;

	snprintf(out, PATH_MAX * 2, "%s", strcmp(root, "/") ? root : "");
	for (j = 0; j < top; j++) {
		size_t cur = strlen(out);
		snprintf(out + cur, (PATH_MAX * 2) - cur, "/%s", stack[j]);
	}
	if (!out[0]) strcpy(out, "/");
}

static void mappath_nl(uint16_t a, char *out)
{
	char tmp[PATH_MAX];
	int i = 0;
	while (mem[(uint16_t)(a + i)] && i < (PATH_MAX - 1)) {
		tmp[i] = mem[(uint16_t)(a + i)];
		i++;
	}
	tmp[i] = 0;

	if (tmp[0] == '\0') {
		if (!empty_is_cwd) {
			out[0] = '\0';
			return;
		}
		strcpy(tmp, ".");
	}

	if (root[0] == '\0') {
		snprintf(out, PATH_MAX * 2, "%s", tmp);
		return;
	}

	char cwd_buf[PATH_MAX];
	const char *stack[1024];
	int top = 0;

	if (tmp[0] != '/') {
		if (getcwd(cwd_buf, sizeof cwd_buf) == NULL) {
			ssize_t n = readlink("/proc/self/cwd", cwd_buf,
			    sizeof cwd_buf - 1);
			char *d;

			if (n < 0 || strncmp(tmp, "..", 2) != 0 ||
			    (tmp[2] != '/' && tmp[2] != '\0')) {
				out[0] = '\0';
				return;
			}
			cwd_buf[n] = 0;
			if ((d = strstr(cwd_buf, " (deleted)")) != NULL) *d = 0;
		}
		size_t rlen = strlen(root);
		int is_root_slash = (strcmp(root, "/") == 0);
		int inside = 0;

		if (is_root_slash) {
			inside = 1;
		} else if (strncmp(cwd_buf, root, rlen) == 0 &&
		           (cwd_buf[rlen] == '\0' || cwd_buf[rlen] == '/')) {
			inside = 1;
		}

		if (inside) {
			char *rel = is_root_slash ? (cwd_buf + 1) : (cwd_buf + rlen);
			char *saveptr1;
			char *tok = strtok_r(rel, "/", &saveptr1);
			while (tok) {
				if (top < 1024) stack[top++] = tok;
				tok = strtok_r(NULL, "/", &saveptr1);
			}
		}
	}

	char tmp_buf[PATH_MAX];
	memcpy(tmp_buf, tmp, sizeof tmp_buf);
	tmp_buf[sizeof(tmp_buf) - 1] = '\0';
	char *saveptr2;
	char *tok = strtok_r(tmp_buf, "/", &saveptr2);
	int ncwd = top;
	while (tok) {
		int dot = strcmp(tok, ".") == 0, dotdot = strcmp(tok, "..") == 0;

		if ((dot || dotdot) && top > ncwd) {
			join_path(out, stack, top);
			if (!is_guest_dir(out)) {
				size_t cur = strlen(out);
				snprintf(out + cur, (PATH_MAX * 2) - cur, "/.");
				return;
			}
		}
		if (dotdot) {
			if (top > 0) top--;
			if (ncwd > top) ncwd = top;
		} else if (!dot) {
			if (top < 1024) stack[top++] = tok;
		}
		tok = strtok_r(NULL, "/", &saveptr2);
	}

	join_path(out, stack, top);
}

void mappath(uint16_t a, char *out)
{
	mappath_nl(a, out);
	unalias_path(out);
}

static inline mode_t host_mode(mode_t m)
{
	return m & (host_enabled ? 07777 : 01777);
}

static int device_ok(const struct stat *st)
{
	unsigned maj = major(st->st_rdev), min = minor(st->st_rdev);

	if (host_enabled || (!S_ISCHR(st->st_mode) && !S_ISBLK(st->st_mode)))
		return 1;
	if (S_ISCHR(st->st_mode) &&
	    ((maj == 1 && (min == 3 || min == 5 || min == 7 || min == 8 || min == 9)) ||
	     (maj == 5 && min == 0)))
		return 1;
	errno = EACCES;
	return 0;
}

static void drop_setid(const char *p)
{
	struct stat st;

	if (!host_enabled && stat(p, &st) == 0 && S_ISREG(st.st_mode) &&
	    (st.st_mode & 06000))
		(void)chmod(p, st.st_mode & 01777);
}

static inline void seterr(int e)
{
	fC = 1;
	R[0] = e;
}

static inline int v4errno(int e)
{
	if (e >= 1 && e <= 30 && e != EINTR && e != EFAULT) return e;
	switch (e) {
	case ENOTEMPTY: return V4_EBUSY;
	case ENAMETOOLONG: case ELOOP: return V4_ENOENT;
	default: return V4_EIO;
	}
}

static inline void hosterr(void)
{
	seterr(v4errno(errno));
}

static inline int copy_across_devices(const char *src, const char *dst)
{
	struct stat st;
	char buf[8192];
	int in, out, saved;
	ssize_t n;

	in = open(src, O_RDONLY | (host_enabled ? 0 : O_NOFOLLOW));
	if (in < 0) return -1;
	if (fstat(in, &st) < 0 || !S_ISREG(st.st_mode)) {
		saved = S_ISREG(st.st_mode) ? errno : EPERM;
		close(in);
		errno = saved;
		return -1;
	}
	out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (out < 0) {
		saved = errno;
		close(in);
		errno = saved;
		return -1;
	}
	while ((n = read(in, buf, sizeof buf)) != 0) {
		char *w = buf;

		if (n < 0) {
			if (errno == EINTR) continue;
			goto fail;
		}
		while (n > 0) {
			ssize_t k = write(out, w, n);

			if (k < 0) {
				if (errno == EINTR) continue;
				goto fail;
			}
			w += k;
			n -= k;
		}
	}
	fchmod(out, host_mode(st.st_mode));
	if (close(out) < 0) {
		out = -1;
		goto fail;
	}
	close(in);
	return 0;
fail:
	saved = errno;
	if (out >= 0) close(out);
	close(in);
	unlink(dst);
	errno = saved;
	return -1;
}

static struct stat dirst[16];
static char fisdir[16];

static uint8_t facc[16] = { 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3 };

static inline int hostfd(int fd)
{
	if (fd < 0 || fd >= V4_NOFILE || fdtab[fd] < 0) {
		seterr(V4_EBADF);
		return -1;
	}
	return fdtab[fd];
}

static inline int allocfd(int h)
{
	int i;

	for (i = 0; i < V4_NOFILE; i++) {
		if (fdtab[i] < 0) {
			fdtab[i] = h;
			fisdir[i] = 0;
			facc[i] = 3;
			return i;
		}
	}
	close(h);
	return -1;
}

static inline void closehost(int h)
{
	int null;

	if (h > 2) { close(h); return; }
	if (h == 2 && (trace || crash_trace)) return;
	null = open("/dev/null", O_RDWR);
	if (null >= 0) {
		dup2(null, h);
		if (null != h) close(null);
	}
}

static inline uint16_t ino16(ino_t i)
{
	uint16_t v = (uint16_t)(i ^ (i >> 16));

	return v ? v : 1;
}

static int open_v4_dir(const char *path)
{
    DIR *dir = opendir(path);
    char tmptpl[] = "/tmp/v4dirXXXXXX";
    struct dirent *ent;
    struct stat st;
    int fd, pass;

    if (!dir) return -1;

    fd = mkstemp(tmptpl);
    if (fd < 0) {
        closedir(dir);
        return -1;
    }
    unlink(tmptpl);

    for (pass = 0; pass < 2; pass++) {
        rewinddir(dir);

        while ((ent = readdir(dir)) != NULL) {
            uint8_t buf[16] = {0};
            int dots = !strcmp(ent->d_name, ".") ||
                       !strcmp(ent->d_name, "..");
            uint16_t ino;
            size_t n;

            if ((pass == 0) != dots) continue;

            const char *name = ent->d_name;
            struct stat self, top;

            if (!host_enabled && !strcmp(name, "..") &&
                fstat(dirfd(dir), &self) == 0 && stat(root, &top) == 0 &&
                self.st_dev == top.st_dev && self.st_ino == top.st_ino)
                name = ".";

            ino = fstatat(dirfd(dir), name, &st,
                          AT_SYMLINK_NOFOLLOW) == 0
                ? ino16(st.st_ino)
                : ino16(ent->d_ino);

            buf[0] = ino;
            buf[1] = ino >> 8;

            {
                char al[15];

                v4_alias(ent->d_name, al);
                n = strlen(al);
                memcpy(buf + 2, al, n);
            }

            if (write(fd, buf, 16) != 16) break;
        }
    }

    closedir(dir);
    lseek(fd, 0, SEEK_SET);
    return fd;
}
static inline long dir_size(const char *path)
{
	DIR *d = opendir(path);
	struct dirent *e;
	long n = 0;

	if (!d) return 32;
	while ((e = readdir(d)) != NULL) n++;
	closedir(d);
	return n * 16;
}

static inline uint8_t map_uid(uid_t u)
{
	return (uint8_t)u;
}

static inline uint8_t map_gid(gid_t g)
{
	return (uint8_t)g;
}

static inline int suser(void)
{
	if (g_uid == 0) return 1;
	seterr(V4_EPERM);
	return 0;
}

static inline int gpid_used(uint16_t g)
{
	int i;

	if (g == my_gpid || g == par_gpid) return 1;
	for (i = 0; i < nkids; i++)
		if (kids[i].g == g) return 1;
	return 0;
}

static inline uint16_t new_gpid(pid_t h, int commit)
{
	if (h > 1 && h <= 65535 && !gpid_used((uint16_t)h))
		return (uint16_t)h;
	while (gpid_used(alt_gpid)) alt_gpid++;
	if (commit) return alt_gpid++;
	return alt_gpid;
}

uint16_t cur_gpid(void)
{
	return my_gpid;
}

uint16_t cur_gppid(void)
{
	return par_gpid;
}

void syscalls_init(void)
{
	time_shift_init();
	pid_t p = getpid();

	my_gpid = (p > 1 && p <= 65535) ? (uint16_t)p : 1;
	par_gpid = 0;
	par_hpid = 0;

	g_uid  = (uint8_t)geteuid();
	g_ruid = (uint8_t)getuid();
	g_gid  = (uint8_t)getegid();
	g_rgid = (uint8_t)getgid();

	for (tty_fd = 0; tty_fd <= 2; tty_fd++)
		if (tcgetattr(tty_fd, &tty_orig) == 0) {
			tty_saved = 1;
			break;
		}
}

static inline int proc_is_us(pid_t p)
{
	char a[64], b[PATH_MAX], c[PATH_MAX];
	ssize_t n1, n2;

	snprintf(a, sizeof a, "/proc/%d/exe", (int)p);
	n1 = readlink(a, b, sizeof b - 1);
	n2 = readlink("/proc/self/exe", c, sizeof c - 1);
	return n1 > 0 && n1 == n2 && memcmp(b, c, n1) == 0;
}

static inline pid_t resolve_pid(uint16_t g)
{
	int i;

	for (i = 0; i < nkids; i++)
		if (kids[i].g == g) return kids[i].h;
	if (g == my_gpid) return getpid();
	if (g == par_gpid && par_hpid && getppid() == par_hpid) return par_hpid;
	if (g > 1 && proc_is_us(g) &&
	    (host_enabled || getpgid(g) == getpgrp())) return g;
	return 0;
}

static inline void reap_kid(pid_t h, uint16_t *g)
{
	int i;

	*g = (uint16_t)h;
	for (i = 0; i < nkids; i++) {
		if (kids[i].h == h) {
			*g = kids[i].g;
			kids[i] = kids[--nkids];
			return;
		}
	}
}

static inline void put16(uint16_t base, int off, uint16_t v)
{
	mem_u_put16((uint16_t)(base + off), v);
}

static inline uint16_t get16(uint16_t a)
{
	if ((a & 1) || !mem_u_ok(a, 2, 0))
		return 0177777;
	return mem[a] | mem[a + 1] << 8;
}

static void putstat(uint16_t ub, const struct stat *st, long size)
{
	uint16_t mode = 0100000;
	uint8_t sb[36] = {0};
	int i;

	if (S_ISDIR(st->st_mode)) mode |= 040000;
	else if (S_ISCHR(st->st_mode)) mode |= 020000;
	else if (S_ISBLK(st->st_mode)) mode |= 060000;
	else if (size > 4096) mode |= 010000;
	mode |= st->st_mode & 06777;

#define SB16(o, v) (sb[o] = (v) & 0xff, sb[(o) + 1] = ((v) >> 8) & 0xff)
	SB16(0, (uint16_t)(major(st->st_dev) << 8 | minor(st->st_dev)));
	SB16(2, ino16(st->st_ino));
	SB16(4, mode);
	sb[6] = st->st_nlink > 255 ? 255 : st->st_nlink;
	sb[7] = map_uid(st->st_uid);
	sb[8] = map_gid(st->st_gid);
	sb[9] = (size >> 16) & 0xff;
	SB16(10, size & 0xffff);
	if (S_ISCHR(st->st_mode) || S_ISBLK(st->st_mode))
		SB16(12, (uint16_t)(major(st->st_rdev) << 8 | minor(st->st_rdev)));
	SB16(28, h2g_time(st->st_atime) >> 16);
	SB16(30, h2g_time(st->st_atime) & 0xffff);
	SB16(32, h2g_time(st->st_mtime) >> 16);
	SB16(34, h2g_time(st->st_mtime) & 0xffff);
#undef SB16
	for (i = 0; i < 36; i += 2)
		put16(ub, i, sb[i] | sb[i + 1] << 8);
}


void tty_restore(void)
{
	if (!is_child && tty_saved) tcsetattr(tty_fd, TCSANOW, &tty_orig);
}

static inline uint16_t tty_get_flags(int h)
{
	struct termios t;
	uint16_t f = 0;

	if (tcgetattr(h, &t) < 0) return TTY_ECHO | TTY_CRMOD;
	if (t.c_lflag & ECHO) f |= TTY_ECHO;
	if (t.c_iflag & ICRNL) f |= TTY_CRMOD;
	if (!(t.c_lflag & ICANON)) f |= TTY_RAW;
	return f;
}

static inline void tty_set_flags(int h, uint16_t f)
{
	struct termios t;

	if (tcgetattr(h, &t) < 0) return;
	if (f & TTY_ECHO) t.c_lflag |= ECHO; else t.c_lflag &= ~ECHO;
	if (f & TTY_RAW) {
		t.c_lflag &= ~(ICANON | ISIG);
		t.c_cc[VMIN] = 1;
		t.c_cc[VTIME] = 0;
	} else {
		t.c_lflag |= ICANON | ISIG;
	}
	if (f & TTY_CRMOD) t.c_iflag |= ICRNL; else t.c_iflag &= ~ICRNL;
	tcsetattr(h, TCSANOW, &t);
}

static inline int ends_with(const char *p, const char *suf)
{
	size_t a = strlen(p), b = strlen(suf);

	return a >= b && !strcmp(p + a - b, suf);
}

static inline int is_dot_entry(const char *p)
{
	return !strcmp(p, ".") || !strcmp(p, "..") ||
	    ends_with(p, "/.") || ends_with(p, "/..");
}

static inline void rawpath(uint16_t a, char *out)
{
	int i = 0;

	while (mem[(uint16_t)(a + i)] && i < PATH_MAX - 1) {
		out[i] = mem[(uint16_t)(a + i)];
		i++;
	}
	out[i] = 0;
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

static inline void host_fds_install(void)
{
	int i;

	fflush(NULL);
	for (i = 0; i < V4_NOFILE; i++) {
		hx_saved[i] = fcntl(i, F_DUPFD_CLOEXEC, 64);
		hx_src[i] = fdtab[i] >= 0 ? fcntl(fdtab[i], F_DUPFD_CLOEXEC, 64) : -1;
	}
	for (i = 0; i < V4_NOFILE; i++) {
		if (hx_src[i] >= 0) dup2(hx_src[i], i);
		else close(i);
	}
}

static inline void host_fds_restore(void)
{
	int i, e = errno;

	for (i = 0; i < V4_NOFILE; i++) {
		if (hx_saved[i] >= 0) {
			dup2(hx_saved[i], i);
			close(hx_saved[i]);
		} else {
			close(i);
		}
		if (hx_src[i] >= 0) close(hx_src[i]);
	}
	errno = e;
}

static inline const char *host_view_path(const char *p)
{
	char pre[PATH_MAX];
	size_t n;

	if (root[0] == '\0' || !strcmp(root, "/"))
		return NULL;
	n = snprintf(pre, sizeof pre, "%s/host", root);
	if (strncmp(p, pre, n) != 0 || (p[n] != '\0' && p[n] != '/'))
		return NULL;
	return p[n] ? p + n : "/";
}

int exec_host_program(const char *path, char **argv)
{
    if (strchr(path, '/') != NULL)
        execv(path, argv);
    else
       execvp(path, argv);
    
    return errno;
}

static inline int is_utmp_path(const char *p)
{
    if (root[0] != '\0' && strcmp(root, "/") != 0) {
        char expected[PATH_MAX * 2];
        snprintf(expected, sizeof expected, "%s/tmp/utmp", root);
        return strcmp(p, expected) == 0;
    }
    return strcmp(p, "/tmp/utmp") == 0;
}

static char detect_tty_char(int tfd, const struct stat *st)
{
    char buf[PATH_MAX];

    const char *tn = ttyname(tfd);
    if (tn && *tn)
        return tn[strlen(tn) - 1];

    char fd_path[32];
    snprintf(fd_path, sizeof(fd_path), "/proc/self/fd/%d", tfd);
    ssize_t len = readlink(fd_path, buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return buf[len - 1];
    }

    if (st && S_ISCHR(st->st_mode)) {
        unsigned int m = minor(st->st_rdev);
        return (m < 10) ? ('0' + m) : ('a' + (m - 10) % 26);
    }

    return '0';
}

static time_t detect_login_time(int tfd, const struct stat *st, const char *user)
{
    setutxent();
    struct utmpx *ut;
    while ((ut = getutxent()) != NULL) {
        if (ut->ut_type != USER_PROCESS)
            continue;

        char user_buf[sizeof(ut->ut_user) + 1];
        size_t ulen = strnlen(ut->ut_user, sizeof(ut->ut_user));
        memcpy(user_buf, ut->ut_user, ulen);
        user_buf[ulen] = '\0';

        if (user && strcmp(user_buf, user) == 0) {
            time_t t = ut->ut_tv.tv_sec;
            endutxent();
            return t;
        }
    }
    endutxent();

    if (tfd >= 0 && st && S_ISCHR(st->st_mode) && st->st_ctime > 0)
        return st->st_ctime;

    return time(NULL);
}

static int open_dynamic_utmp(void)
{
    int fd = -1;
#ifdef SYS_memfd_create
    fd = syscall(SYS_memfd_create, "v4utmp", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        char tmptpl[] = "/tmp/v4utmpXXXXXX";
        fd = mkstemp(tmptpl);
        if (fd < 0) return -1;
        unlink(tmptpl);
    }

    uint8_t entry[16] = {0};
    const char *user = host_enabled ? getenv("USER") : "user";
    if (!user) {
        struct passwd *pw = getpwuid(getuid());
        if (pw) user = pw->pw_name;
    }
    if (!user) user = "user";
    strncpy((char *)entry, user, 8);

    int tfd = !host_enabled ? -1 :
              isatty(0) ? 0 : isatty(1) ? 1 : isatty(2) ? 2 : -1;
    struct stat st;
    int have_stat = (tfd >= 0 && fstat(tfd, &st) == 0);

    entry[8] = (tfd >= 0) ? detect_tty_char(tfd, have_stat ? &st : NULL) : '0';
    entry[9] = 0;

    time_t login_time = host_enabled
        ? detect_login_time(tfd, have_stat ? &st : NULL, user) : time(NULL);

    uint32_t gtime = h2g_time(login_time);
    entry[10] = (gtime >> 16) & 0xff;
    entry[11] = (gtime >> 24) & 0xff;
    entry[12] = gtime & 0xff;
    entry[13] = (gtime >> 8) & 0xff;

    if (write(fd, entry, sizeof entry) != sizeof entry) {
        close(fd);
        return -1;
    }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

static void do_sys(int n, uint16_t *a)
{
	int i;
	char p[PATH_MAX * 2];
	int r, fd, h;

	fC = 0;
	if (path_args_bad(n, a)) { sys_efault(); return; }
	switch (n) {
	case V4_NULLSYS:
		return;
	case V4_EXIT:
		throttle_flush();
		exit(R[0] & 0377);
	case V4_FORK: {
		if (nkids >= MAXKIDS) { seterr(V4_EAGAIN); PC += 2; return; }
		fflush(NULL);
		r = fork();
		if (r < 0) { hosterr(); PC += 2; return; }
		trace_multi = 1;
		if (r == 0) {
			uint16_t child = new_gpid(getpid(), 0);

			is_child = 1;
			par_gpid = my_gpid;
			par_hpid = getppid();
			my_gpid = child;
			nkids = 0;
			R[0] = par_gpid;
			panel_after_fork();
		} else {
			uint16_t child = new_gpid(r, 1);

			kids[nkids].g = child;
			kids[nkids].h = r;
			nkids++;
			R[0] = child;
			PC += 2;
		}
		return;
	}
	case V4_READ:
		h = hostfd(R[0]);
		if (h < 0) return;
		if (!(facc[R[0]] & 1)) { seterr(V4_EBADF); return; }
		if (!mem_u_ok(a[0], a[1], 1)) { sys_efault(); return; }
		r = read(h, mem + a[0], a[1]);
		if (r < 0) {
			if (errno == EINTR) return;
			hosterr();
		} else R[0] = r;
		return;
	case V4_WRITE:
		h = hostfd(R[0]);
		if (h < 0) return;
		if (!(facc[R[0]] & 2)) { seterr(V4_EBADF); return; }
		if (!mem_u_ok(a[0], a[1], 0)) { sys_efault(); return; }
		r = write(h, mem + a[0], a[1]);
		if (r < 0) {
			if (errno == EINTR) return;
			if (errno == EPIPE) { R[0] = 0; return; }
			hosterr();
		} else R[0] = r;
		return;
	case V4_OPEN: {
		struct stat st;
		int m = (a[1] + 1) & 3;

		mappath(a[0], p);
		if (is_utmp_path(p) && m == 1) {
			r = open_dynamic_utmp();
			st.st_mode = 0;
		} else if (jail_follow(p, sizeof p)) {
			r = -1;
		} else if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
			if (m & 2) { seterr(V4_EISDIR); return; }
			r = open_v4_dir(p);
		} else {
			if (stat(p, &st) == 0 && !device_ok(&st)) { hosterr(); return; }
			if (m & 2) drop_setid(p);
			r = open(p, m == 2 ? O_WRONLY : m == 3 ? O_RDWR : O_RDONLY);
			st.st_mode = 0;
		}
		if (r < 0) { hosterr(); return; }
		fd = allocfd(r);
		if (fd < 0) { seterr(V4_EMFILE); return; }
		facc[fd] = m;
		if (S_ISDIR(st.st_mode)) {
			fisdir[fd] = 1;
			dirst[fd] = st;
		}
		R[0] = fd;
		return;
	}
	case V4_CLOSE:
		fd = R[0];
		h = hostfd(fd);
		if (h < 0) return;
		closehost(h);
		fdtab[fd] = -1;
		fisdir[fd] = 0;
		facc[fd] = 3;
		return;
	case V4_WAIT: {
		int st;
		uint16_t g;

		r = wait(&st);
		if (r < 0) {
			if (errno == EINTR) return;
			seterr(V4_ECHILD);
			return;
		}
		reap_kid(r, &g);
		R[0] = g;
		if (WIFEXITED(st)) R[1] = WEXITSTATUS(st) << 8;
		else {
			int sg = host_to_guest_sig(WTERMSIG(st));

			if (!sg) sg = V4_SIGKIL;
			R[1] = sg;
			if ((sg >= V4_SIGQIT && sg <= V4_SIGFPT) ||
			    (sg >= V4_SIGBUS && sg < V4_NSIG))
				R[1] |= 0200;
		}
		return;
	}
	case V4_CREAT: {
		mode_t mode = host_mode(a[1]);
		char entry[PATH_MAX * 2];
		struct stat st;

		mappath(a[0], p);
		snprintf(entry, sizeof entry, "%s", p);
		if (jail_entry(entry, sizeof entry)) { hosterr(); return; }
		r = open(entry, O_WRONLY | O_CREAT | O_EXCL, 0600);
		if (r >= 0) {
			fchmod(r, mode);
		} else if (errno == EEXIST && jail_follow(p, sizeof p) == 0) {
			if (stat(p, &st) == 0 && !device_ok(&st)) { hosterr(); return; }
			drop_setid(p);
			r = open(p, O_WRONLY | O_TRUNC);
		}
		if (r < 0) { hosterr(); return; }
		fd = allocfd(r);
		if (fd < 0) { seterr(V4_EMFILE); return; }
		facc[fd] = 2;
		R[0] = fd;
		return;
	}
	case V4_LINK: {
		char q[PATH_MAX * 2];
		struct stat st;

		char raw[PATH_MAX];

		mappath(a[0], p);
		mappath(a[1], q);
		rawpath(a[1], raw);
        if (is_dot_entry(raw)) {
            tnote("no-op: host directories already have . and ..");
            if (jail_follow(p, sizeof p) || stat(p, &st) < 0) hosterr();
            else if (!S_ISDIR(st.st_mode)) seterr(V4_EPERM);
            return;
        }
		if (jail_entry(p, sizeof p) || jail_entry(q, sizeof q)) { hosterr(); return; }
		if (link(p, q) < 0) {
			if (errno == EXDEV) {
				tnote("link: EXDEV, falling back to copy");
				if (copy_across_devices(p, q) == 0) return;
			}
			hosterr();
		}
		return;
	}
	case V4_UNLINK: {
		struct stat st;

		char raw[PATH_MAX];

		mappath(a[0], p);
		rawpath(a[0], raw);
		if (is_dot_entry(raw)) {
			tnote("no-op: rmdir dropping . or ..");
			return;
		}
		if (jail_entry(p, sizeof p)) { hosterr(); return; }
		if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
			tnote("unlink of a directory translated to rmdir");
			if (rmdir(p) < 0) hosterr();
			return;
		}
		if (unlink(p) < 0) hosterr();
		return;
	}
	case V4_EXEC: {
		char *av[260] = {0};
		static char strs[640];
		int na = 0, nc = 0;
		uint16_t ap = a[1], s;
		char original_guest_path[PATH_MAX];

		rawpath(a[0], original_guest_path);
		
		while ((s = get16(ap)) != 0) {
			if (s == 0177777) { seterr(V4_EFAULT); return; }
			av[na++] = strs + nc;
			for (;;) {
				char c;

				if (!mem_u_ok(s, 1, 0)) { seterr(V4_EFAULT); return; }
				c = mem[s++];
				if (nc > V4_MAX_ARGS_LEN) { seterr(V4_E2BIG); return; }
				strs[nc++] = c;
				if (!c) break;
			}
			ap += 2;
			if (na >= 259) { seterr(V4_E2BIG); return; }
		}

		if (stop_at_exec) {
			printf("EXEC %s", original_guest_path);
			for (i = 0; i < na; i++) printf(" %s", av[i]);
			printf("\n");
			fflush(stdout);
			exit(0);
		}

		char mapped_p[PATH_MAX * 2];
		mappath(a[0], mapped_p);
		if (load_image(mapped_p, na, av) == 0) {
			tnote("image replaced; signals reset, FP state cleared");
			return;
		}

		if (load_errno == V4_ENOEXEC || load_errno == V4_ENOENT) {
			if (root[0] != '\0' && strchr(original_guest_path, '/') == NULL) {
				static const char *gdirs[] = { "/bin/", "/usr/bin/" };
				const char *rt = strcmp(root, "/") == 0 ? "" : root;
				char cand[PATH_MAX * 2];
				int k;

				for (k = 0; k < 2; k++) {
					snprintf(cand, sizeof cand, "%s%s%s", rt, gdirs[k], original_guest_path);
					if (load_image(cand, na, av) == 0) {
						tnote("bare name resolved to guest %s%s", gdirs[k], original_guest_path);
						return;
					}
				}
			}

			if (!host_enabled) { seterr(load_errno); return; }

			if (trace & TR_SYS)
				tr_line("exec: %s not a V4 binary, handing to host", original_guest_path);
			
			char cwd[PATH_MAX], hcwd[PATH_MAX], oldpwd[PATH_MAX] = "";
			int v4e;
			int cwd_saved = getcwd(cwd, sizeof cwd) != NULL;
			const char *op = getenv("PWD");

			if (op) snprintf(oldpwd, sizeof oldpwd, "%s", op);
			if (cwd_saved) {
				const char *hp = host_view_path(cwd);

				if (hp)
					(void)chdir(hp);
				if (getcwd(hcwd, sizeof hcwd) != NULL)
					setenv("PWD", hcwd, 1);
			}

			host_fds_install();
			if (host_enabled && strncmp(original_guest_path, "/host", 5) == 0 &&
			    (original_guest_path[5] == '/' || original_guest_path[5] == '\0')) {
				const char *direct_path = original_guest_path + 5;
				if (*direct_path == '\0') direct_path = "/";
				
				if (na > 0) av[0] = (char *)direct_path;
				else { av[0] = (char *)direct_path; na = 1; }
				
				execv(direct_path, av);
			} 
			else if (strchr(original_guest_path, '/') == NULL) {
				if (na == 0) { av[0] = original_guest_path; na = 1; }
				execvp(original_guest_path, av);
			} 
			else {
				if (na == 0) { av[0] = mapped_p; na = 1; }
				else { av[0] = mapped_p; }
				execv(mapped_p, av);
			}
			host_fds_restore();
			v4e = v4errno(errno);
			if (cwd_saved && chdir(cwd) == 0 && oldpwd[0])
				setenv("PWD", oldpwd, 1);
			seterr(v4e);
			return;
		}
		seterr(load_errno);
		return;
	}
	case V4_CHDIR: {
		struct stat st;

		mappath(a[0], p);
		if (jail_follow(p, sizeof p)) { hosterr(); return; }
		if (stat(p, &st) == 0 && !S_ISDIR(st.st_mode)) { seterr(V4_ENOTDIR); return; }
		if (chdir(p) < 0) { hosterr(); return; }
		if (root[0] != '\0' && strcmp(root, "/") != 0) {
			char cwd[PATH_MAX];

			if (getcwd(cwd, sizeof cwd)) {
				size_t rlen = strlen(root);

				if (strncmp(cwd, root, rlen) != 0 ||
				    (cwd[rlen] != '\0' && cwd[rlen] != '/'))
					if (chdir(root) < 0) { }
			}
		}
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
		if (!host_enabled && (m & 020000)) { seterr(V4_EPERM); return; }
		mappath(a[0], p);
		if (jail_entry(p, sizeof p)) { hosterr(); return; }
		switch (m & 060000) {
		case 040000:
			tnote("mknod(IFDIR) translated to mkdir");
			r = mkdir(p, (m & 0777) ? (m & 0777) : 0755);
			break;
		case 020000:
			r = mknod(p, S_IFCHR | (m & 0777), makedev(a[2] >> 8, a[2] & 0377));
			break;
		case 060000:
			r = mknod(p, S_IFBLK | (m & 0777), makedev(a[2] >> 8, a[2] & 0377));
			break;
		default: {
			int f = open(p, O_WRONLY | O_CREAT | O_EXCL, m & 0777);

			r = f;
			if (f >= 0) close(f);
		}
		}
		if (r < 0) hosterr();
		return;
	}
	case V4_CHMOD:
		mappath(a[0], p);
		if (jail_follow(p, sizeof p) || chmod(p, host_mode(a[1])) < 0) hosterr();
		return;
	case V4_CHOWN: {
		struct stat st;

		mappath(a[0], p);
		if (jail_follow(p, sizeof p) || stat(p, &st) < 0) { hosterr(); return; }
		if (map_uid(st.st_uid) == (a[1] & 0377)) return;
		if (a[1] == 0) {
			if (chown(p, geteuid(), -1) < 0) hosterr();
			return;
		}
		if (chown(p, a[1], -1) < 0) hosterr();
		return;
	}
	case V4_BREAK:
		r = mem_sbreak(a[0]);
		if (r) seterr(r);
		return;
	case V4_STAT: {
		struct stat st;
		mappath(a[0], p);
		if (is_utmp_path(p)) {
			memset(&st, 0, sizeof st);
			st.st_mode = S_IFREG | 0644;
			st.st_nlink = 1;
			st.st_uid = getuid();
			st.st_gid = getgid();
			st.st_size = 16;
			st.st_atime = st.st_mtime = time(NULL);
			putstat(a[1], &st, 16);
			return;
		}
		if (jail_follow(p, sizeof p) || stat(p, &st) < 0) { hosterr(); return; }
		putstat(a[1], &st, S_ISDIR(st.st_mode) ? dir_size(p) : st.st_size);
		return;
	}
	case V4_SEEK: {
		int16_t w = (int16_t)a[1];
		off_t off;
		int wh;
		h = hostfd(R[0]);
		if (h < 0) return;
		if (w < 0 || w > 5) { seterr(V4_EINVAL); return; }
		off = (w == 0 || w == 3) ? (off_t)a[0] : (off_t)(int16_t)a[0];
		if (w > 2) off *= 512;
		wh = (w == 0 || w == 3) ? SEEK_SET : (w == 1 || w == 4) ? SEEK_CUR : SEEK_END;
		if (lseek(h, off, wh) < 0) {
			struct stat st;
			int e = errno;

			if (e == ESPIPE && fstat(h, &st) == 0 && S_ISCHR(st.st_mode))
				return;
			errno = e;
			hosterr();
		}
		return;
	}
	case V4_MOUNT: {
		struct stat st;

		mappath(a[0], p);
		if (jail_follow(p, sizeof p) || stat(p, &st) < 0) { hosterr(); return; }
		if (!S_ISBLK(st.st_mode)) { seterr(V4_ENOTBLK); return; }
		tnote("host block device has no v4 driver");
		seterr(V4_ENXIO);
		return;
	}
	case V4_UMOUNT: {
		struct stat st;

		mappath(a[0], p);
		if (jail_follow(p, sizeof p) || stat(p, &st) < 0) { hosterr(); return; }
		if (!S_ISBLK(st.st_mode)) { seterr(V4_ENOTBLK); return; }
		tnote("nothing is ever mounted");
		seterr(V4_EINVAL);
		return;
	}
	case V4_SETUID:
		r = R[0] & 0377;
		if (g_ruid == r || suser()) g_uid = g_ruid = r;
		return;
	case V4_GETUID:
		R[0] = g_uid << 8 | g_ruid;
		return;
	case V4_STIME:
		if (!suser()) return;
		tnote("clock offset kept in the emulator only");
		time_off = (long)((uint32_t)R[0] << 16 | R[1])
				- (long)h2g_time(time(NULL));
		return;
	case V4_FSTAT: {
		struct stat st;

		fd = R[0];
		h = hostfd(fd);
		if (h < 0) return;
		if (fisdir[fd]) {
			off_t cur = lseek(h, 0, SEEK_CUR);
			off_t sz = lseek(h, 0, SEEK_END);
			if (cur >= 0)
				lseek(h, cur, SEEK_SET);
			putstat(a[0], &dirst[fd], sz >= 0 ? (long)sz : 0);
			return;
		}
		if (fstat(h, &st) < 0) { hosterr(); return; }
		putstat(a[0], &st, st.st_size);
		return;
	}
	case V4_SMDATE:
		return;
	case V4_STTY:
		h = hostfd(R[0]);
		if (h < 0) return;
		if (!isatty(h)) { seterr(V4_ENOTTY); return; }
		if ((a[0] & 1) || !mem_u_ok(a[0], 6, 0)) { sys_efault(); return; }
		tnote("flags applied to host termios (echo/raw/crmod)");
		tty_set_flags(h, get16((uint16_t)(a[0] + 4)));
		return;
	case V4_GTTY:
		h = hostfd(R[0]);
		if (h < 0) return;
		if (!isatty(h)) { seterr(V4_ENOTTY); return; }
		if ((a[0] & 1) || !mem_u_ok(a[0], 6, 1)) { sys_efault(); return; }
		put16(a[0], 0, 0);
		put16(a[0], 2, ('@' << 8) | '#');
		put16(a[0], 4, tty_get_flags(h));
		return;
	case V4_NICE: {
		int v = (int16_t)R[0];

		if (v > 20) v = 20;
		if (v < 0 && !suser()) v = 0;
		g_nice = v < 0 ? 0 : v;
		if (v > 0) { errno = 0; if (nice(v) < 0 && errno) { } }
		return;
	}
	case V4_SLEEP:
		sleep(R[0]);
		return;
	case V4_SYNC:
		sync();
		return;
	case V4_KILL: {
		pid_t hp;
		int hs;

		hp = resolve_pid(R[0]);
		if (!hp) { seterr(V4_ESRCH); return; }
		if (a[0] == 0 || a[0] >= V4_NSIG) return;
		hs = guest_to_host_sig(a[0]);
		if (hp == getpid()) {
			sig_pending |= 1 << a[0];
			return;
		}
		if (kill(hp, hs) < 0) seterr(errno == ESRCH ? V4_ESRCH : V4_EPERM);
		return;
	}
	case V4_GETSWIT:
		R[0] = panel_switches();
		return;
	case V4_DUP:
		fd = R[0];
		h = hostfd(fd);
		if (h < 0) return;
		r = dup(h);
		if (r < 0) { seterr(V4_EMFILE); return; }
		i = allocfd(r);
		if (i < 0) { seterr(V4_EMFILE); return; }
		fisdir[i] = fisdir[fd];
		dirst[i] = dirst[fd];
		facc[i] = facc[fd];
		R[0] = i;
		return;
	case V4_PIPE: {
		int pfd[2], fd0, fd1;

		if (pipe(pfd) < 0) { seterr(V4_ENFILE); return; }
		fd1 = allocfd(pfd[1]);
		if (fd1 < 0) { close(pfd[0]); seterr(V4_EMFILE); return; }
		fd0 = allocfd(pfd[0]);
		if (fd0 < 0) {
			closehost(fdtab[fd1]);
			fdtab[fd1] = -1;
			seterr(V4_EMFILE);
			return;
		}
		R[0] = fd0;
		R[1] = fd1;
		return;
	}
	case V4_TIMES: {
		struct tms t;
		long hz = sysconf(_SC_CLK_TCK);
		uint32_t utime, stime_, cutime, cstime;

		times(&t);
		if (hz <= 0) hz = 60;
		utime = (uint64_t)t.tms_utime * 60 / hz;
		stime_ = (uint64_t)t.tms_stime * 60 / hz;
		cutime = (uint64_t)t.tms_cutime * 60 / hz;
		cstime = (uint64_t)t.tms_cstime * 60 / hz;
		put16(a[0], 0, utime & 0xffff);
		put16(a[0], 2, stime_ & 0xffff);
		put16(a[0], 4, (cutime >> 16) & 0xffff);
		put16(a[0], 6, cutime & 0xffff);
		put16(a[0], 8, (cstime >> 16) & 0xffff);
		put16(a[0], 10, cstime & 0xffff);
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
		if (g_rgid == r || suser()) g_gid = g_rgid = r;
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
		sig_pending &= ~(1 << s);
		sig_set(s, a[1]);
		return;
	}
	default: /* 20 26 27 29 33 39 40 45 49-63: nosys */
		sys_nosys();
		return;
	}
}

static void hostnote(int n, const uint16_t *a, char *out)
{
	char raw[PATH_MAX], host[PATH_MAX * 2];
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
		if (which[k] < 0) continue;
		rawpath(a[which[k]], raw);
		mappath(a[which[k]], host);
		if (strcmp(raw, host) != 0)
			snprintf(out + strlen(out), 600 - strlen(out), "%shost %s",
			    out[0] ? ", " : "", host);
	}
}

static void fdnote(int n)
{
	switch (n) {
	case 5: case 8: case 41:
		if (!fC && R[0] < V4_NOFILE && fdtab[R[0]] >= 0)
			tnote("fd %u -> host fd %d%s", R[0], fdtab[R[0]],
			    fisdir[R[0]] ? " (directory synthesised as v4 16-byte entries)" : "");
		break;
	case 42:
		if (!fC && R[0] < V4_NOFILE && R[1] < V4_NOFILE)
			tnote("fds %u,%u -> host fds %d,%d", R[0], R[1], fdtab[R[0]],
			    fdtab[R[1]]);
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
	jail_release();
	if (traced) {
		fdnote(n);
		trace_sys_line(n, a, r0in, r1in, pre, hn, deferred);
	}
}