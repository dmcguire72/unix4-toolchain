#ifndef V4WIN_H
#define V4WIN_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "pdp11.h"

#define GPATH_MAX   1024
#define HPATH_MAX   4096
#define HPATH_UTF8  (HPATH_MAX * 3)

#define V4_SIGEXIT_BASE  0xE0F40000u
#define V4_SIGEXIT(g)    (V4_SIGEXIT_BASE | (unsigned)(g))

enum hkind {
	HK_REAL,
	HK_HOSTROOT,
	HK_NULLDEV,
	HK_TTYDEV,
};

extern wchar_t g_root[HPATH_MAX];
extern char    g_cwd[GPATH_MAX];

int  utf8_to_w(const char *s, wchar_t *out, size_t outn);
int  w_to_utf8(const wchar_t *w, char *out, size_t outn);
int  gname_to_w(const char *s, size_t n, wchar_t *out, size_t outn);
int  wname_to_g(const wchar_t *w, size_t n, char *out, size_t outn);

void tty_save(void);
extern int empty_is_cwd;
int  gpath_abs(const char *in, char *out);
int  gpath_map(const char *gabs, wchar_t *out);
int  gpath_from_host(const wchar_t *h, char *out, size_t n);
const wchar_t *strip_verbatim(const wchar_t *p, wchar_t *buf, size_t n);

int  set_root(const wchar_t *dir);

void guest_str(uint16_t a, char *out, size_t n);
int  guest_path(uint16_t a, char *gabs, wchar_t *host);

struct vstat {
	uint16_t dev, ino, mode, rdev;
	uint8_t  nlink, uid, gid;
	uint32_t size;
	int64_t  atime, mtime;
};

int  vstat_path(const char *gabs, struct vstat *st);
int  vstat_handle(HANDLE h, struct vstat *st);
uint16_t fold16(uint64_t v);

int  dir_snapshot(const char *gabs, uint8_t **buf, uint32_t *len);
typedef int (*dir_cb)(const wchar_t *name, size_t nlen, uint64_t id,
		      DWORD attr, void *ctx);
int  dir_enum(const wchar_t *hdir, dir_cb cb, void *ctx);

void v4_alias(const char *name, char out[15]);

long v4_gmtoff(time_t t);

enum gkind {
	GF_FILE,
	GF_PIPE,
	GF_CON,
	GF_MEM,
};

struct gfile {
	int      refs;
	int      kind;
	HANDLE   h;
	int      rd, wr;
	uint8_t *buf;
	uint32_t len, pos;
	struct vstat st;
};

extern struct gfile *gfd[V4_NOFILE];

struct gfile *gf_new(int kind);
void gf_unref(struct gfile *f);
int  gf_install(struct gfile *f);
void files_init_std(void);

int  gf_read(struct gfile *f, uint8_t *dst, uint32_t n);
int  gf_write(struct gfile *f, const uint8_t *src, uint32_t n);
HANDLE con_in(void);
HANDLE con_out(void);
HANDLE gf_host_handle(struct gfile *f, int for_write);

uint16_t tty_get(void);
void tty_set(uint16_t flags);
extern int tty_crmod;

#define MAXKIDS 50

struct kid {
	uint16_t g;
	DWORD    pid;
	HANDLE   h;
};

extern struct kid kids[MAXKIDS];
extern int nkids;
extern uint16_t my_gpid, par_gpid, alt_gpid;
extern DWORD par_hpid;
extern uint8_t g_uid, g_ruid, g_gid, g_rgid, g_nice;
extern long time_off;
extern uint64_t child_ticks_user, child_ticks_sys;

int  do_fork(void);
int  fork_child_main(const wchar_t *arg);
int  do_wait(uint16_t *gpid, uint16_t *status);
int  do_kill(uint16_t gpid, int sig);
int  host_spawn_and_exit(const wchar_t *prog, char **av, int na);
int  host_search(const char *name, wchar_t *out);
uint16_t decode_exit(DWORD code);
uint16_t new_gpid(DWORD h, int commit);

extern HANDLE sig_event;
extern volatile LONG proxy_mode;
extern HANDLE proxy_child;
void post_signal(int g);
int  ipc_send(DWORD pid, int g);
int  ipc_exists(DWORD pid);
int  sig_interrupted(void);
V4_NORETURN void exit_by_signal(int g);
int  wait_interruptible(HANDLE *hs, DWORD n, DWORD ms);

int  win_errno(DWORD e);
V4_NORETURN void v4_exit(int code);
uint32_t h2g_time(int64_t t);
int64_t  filetime_to_unix(const FILETIME *ft);
void time_init(void);
uint32_t guest_now(void);
extern long time_shift;
extern int tz_comp;


void ipc_join_session(DWORD top);
DWORD ipc_session(void);
int ipc_in_session(DWORD pid);

#endif /* V4WIN_H */
