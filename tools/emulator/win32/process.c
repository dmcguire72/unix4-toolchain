#include "win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>


struct kid kids[MAXKIDS];
int nkids;
uint16_t my_gpid, par_gpid, alt_gpid = 30000;
DWORD par_hpid;
uint64_t child_ticks_user, child_ticks_sys;

#define FORK_MAGIC 0x57463456u	/* "V4FW" */

struct fobj {
	int32_t  kind, rd, wr;
	uint64_t h;
	uint32_t len, pos, off;
	struct vstat st;
};

struct fstate {
	uint32_t magic, total;
	uint16_t R[8];
	int32_t  fN, fZ, fV, fC, fT;
	uint64_t ac[FP_NUM_AC];
	uint16_t fps, fec, fea;
	int32_t  fpN, fpZ, fpV, fpC;
	uint32_t mem_brk, stack_lo, mem_text_end, mem_data_base;
	uint16_t sigtab[64];
	uint16_t prof_buf, prof_len, prof_off, prof_scale;
	int32_t  trace, crash_trace, stop_at_exec, host_enabled, tty_crmod, tz_comp;
	uint16_t my_gpid, par_gpid, alt_gpid;
	uint32_t par_hpid, session;
	uint8_t  g_uid, g_ruid, g_gid, g_rgid, g_nice;
	int64_t  time_off, time_shift;
	uint16_t img_magic, img_ts, img_ds, img_bs, img_sp;
	uint32_t img_dbase, img_end;
	wchar_t  root[HPATH_MAX];
	char     cwd[GPATH_MAX];
	char     trace_path[1024];
	uint16_t fault_addr;
	int32_t  fault_valid;
	char     img_path[HPATH_UTF8];
    int32_t  img_argc;
    uint32_t img_argv_len, img_argv_off;
    uint32_t sym_len, sym_off;
    int32_t  nobj;

	struct fobj obj[V4_NOFILE];
	int32_t  fdmap[V4_NOFILE];
	uint8_t  mem[V4_MEM_LOGICAL];
};

uint16_t new_gpid(DWORD h, int commit)
{
	int i, used;

	for (;;) {
		uint16_t cand = (h > 1 && h <= 65535) ? (uint16_t)h : alt_gpid;

		used = cand == my_gpid || cand == par_gpid;
		for (i = 0; i < nkids && !used; i++)
			if (kids[i].g == cand) used = 1;
		if (!used) {
			if (cand == alt_gpid && commit) alt_gpid++;
			return cand;
		}
		if (cand != alt_gpid) h = 0;
		else alt_gpid++;
	}
}

static int add_handle(HANDLE *list, int n, HANDLE h)
{
	int i;

	if (!h || h == INVALID_HANDLE_VALUE) return n;
	for (i = 0; i < n; i++) if (list[i] == h) return n;
	SetHandleInformation(h, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
	list[n] = h;
	return n + 1;
}

static int spawn(const wchar_t *app, wchar_t *cmd, const wchar_t *cwd,
		 HANDLE *inh, int ninh, HANDLE std[3], DWORD flags,
		 PROCESS_INFORMATION *pi)
{
	STARTUPINFOEXW si;
	SIZE_T sz = 0;
	BOOL ok;
	DWORD err;

	memset(&si, 0, sizeof si);
	si.StartupInfo.cb = sizeof si;
	if (std) {
		si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		si.StartupInfo.hStdInput = std[0];
		si.StartupInfo.hStdOutput = std[1];
		si.StartupInfo.hStdError = std[2];
	}
	InitializeProcThreadAttributeList(NULL, 1, 0, &sz);
	si.lpAttributeList = malloc(sz);
	if (!si.lpAttributeList) return ERROR_NOT_ENOUGH_MEMORY;
	if (!InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &sz) ||
	    (ninh && !UpdateProcThreadAttribute(si.lpAttributeList, 0,
						PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
						inh, ninh * sizeof(HANDLE), NULL, NULL))) {
		err = GetLastError();
		free(si.lpAttributeList);
		return err;
	}
	ok = CreateProcessW(app, cmd, NULL, NULL, ninh > 0,
			    flags | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
			    NULL, cwd, &si.StartupInfo, pi);
	err = ok ? 0 : GetLastError();
	DeleteProcThreadAttributeList(si.lpAttributeList);
	free(si.lpAttributeList);
	return err;
}

static HANDLE kid_job;

static void job_adopt(HANDLE proc)
{
	if (!kid_job) {
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION li;

		kid_job = CreateJobObjectW(NULL, NULL);
		if (!kid_job) return;
		memset(&li, 0, sizeof li);
		li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		SetInformationJobObject(kid_job, JobObjectExtendedLimitInformation, &li, sizeof li);
	}
	AssignProcessToJobObject(kid_job, proc);
}

int do_fork(void)
{
	SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
	struct gfile *objs[V4_NOFILE];
	HANDLE inh[V4_NOFILE + 1], map;
	struct fstate *s;
	PROCESS_INFORMATION pi;
	wchar_t exe[HPATH_MAX], cmd[HPATH_MAX + 64];
	const uint8_t *symraw;
	unsigned nsym_bytes = 0;
	uint32_t total = sizeof *s, extra = 0;
	int nobj = 0, ninh = 0, i, j;
	DWORD err;

	if (nkids >= MAXKIDS) return V4_EAGAIN;
	fflush(NULL);
	for (i = 0; i < V4_NOFILE; i++) {
		if (!gfd[i]) continue;
		for (j = 0; j < nobj; j++) if (objs[j] == gfd[i]) break;
		if (j == nobj) {
			objs[nobj++] = gfd[i];
			if (gfd[i]->kind == GF_MEM) {
				if (gfd[i]->len > UINT32_MAX - total - extra)
					return V4_ENOMEM;
				extra += gfd[i]->len;
			}
		}
	}
	if (img.argv && img.argv_len > 0) {
		if (img.argv_len > UINT32_MAX - total - extra)
			return V4_E2BIG;
		extra += (uint32_t)img.argv_len;
	}
	symraw = sym_raw(&nsym_bytes);
	if (symraw && nsym_bytes > 0) {
		if (nsym_bytes > UINT32_MAX - total - extra)
			return V4_ENOMEM;
		extra += nsym_bytes;
	}
	total += extra;

	map = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, total, NULL);
	if (!map) return V4_EAGAIN;
	s = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
	if (!s) { CloseHandle(map); return V4_EAGAIN; }

	s->magic = FORK_MAGIC;
	s->total = total;
	memcpy(s->R, R, sizeof s->R);
	s->R[0] = my_gpid;
	s->fN = fN; s->fZ = fZ; s->fV = fV; s->fC = 0; s->fT = fT;
	s->fault_addr = fault_addr; s->fault_valid = fault_valid;
	memcpy(s->ac, ac, sizeof s->ac);
	s->fps = fps; s->fec = fec; s->fea = fea;
	s->fpN = fpN; s->fpZ = fpZ; s->fpV = fpV; s->fpC = fpC;
	s->mem_brk = mem_brk;
	s->stack_lo = stack_lo;
	s->mem_text_end = mem_text_end;
	s->mem_data_base = mem_data_base;
	memcpy(s->sigtab, sigtab, sizeof s->sigtab);
	s->prof_buf = prof_buf; s->prof_len = prof_len;
	s->prof_off = prof_off; s->prof_scale = prof_scale;
	s->trace = trace; s->crash_trace = crash_trace;
	s->stop_at_exec = stop_at_exec; s->host_enabled = host_enabled;
	s->tty_crmod = tty_crmod; s->tz_comp = tz_comp;
	s->session = ipc_session();
	s->g_uid = g_uid; s->g_ruid = g_ruid; s->g_gid = g_gid; s->g_rgid = g_rgid;
	s->g_nice = g_nice;
	s->time_off = time_off;
	s->time_shift = time_shift;
	s->img_magic = img.magic; s->img_ts = img.ts; s->img_ds = img.ds;
	s->img_bs = img.bs; s->img_sp = img.initial_sp;
	s->img_dbase = img.dbase; s->img_end = img.image_end;
	wcscpy(s->root, g_root);
	snprintf(s->cwd, sizeof s->cwd, "%s", g_cwd);
	snprintf(s->trace_path, sizeof s->trace_path, "%s", trace_path());
	snprintf(s->img_path, sizeof s->img_path, "%s", img.path ? img.path : "");
	memcpy(s->mem, mem, sizeof s->mem);

	ninh = add_handle(inh, ninh, map);
	s->nobj = nobj;
	extra = sizeof *s;
	for (j = 0; j < nobj; j++) {
		struct gfile *f = objs[j];
		struct fobj *o = &s->obj[j];

		o->kind = f->kind; o->rd = f->rd; o->wr = f->wr;
		o->h = (uint64_t)(uintptr_t)f->h;
		o->st = f->st;
		if (f->kind == GF_MEM) {
			o->len = f->len;
			o->pos = f->pos;
			o->off = extra;
			if (f->len) memcpy((uint8_t *)s + extra, f->buf, f->len);
			extra += f->len;
		} else if (f->kind == GF_FILE || f->kind == GF_PIPE) {
			ninh = add_handle(inh, ninh, f->h);
		}
	}
	
	s->img_argc = img.argc;

	if (img.argv && img.argv_len > 0) {
		s->img_argv_len = (uint32_t)img.argv_len;
		s->img_argv_off = extra;
		memcpy((uint8_t *)s + extra, img.argv, img.argv_len);
		extra += (uint32_t)img.argv_len;
	} else {
		s->img_argv_len = 0;
		s->img_argv_off = 0;
	}
	if (symraw && nsym_bytes > 0) {
		s->sym_len = nsym_bytes;
		s->sym_off = extra;
		memcpy((uint8_t *)s + extra, symraw, nsym_bytes);
		extra += nsym_bytes;
	} else {
		s->sym_len = 0;
		s->sym_off = 0;
	}
	for (i = 0; i < V4_NOFILE; i++) {
		s->fdmap[i] = -1;
		for (j = 0; gfd[i] && j < nobj; j++)
			if (objs[j] == gfd[i]) s->fdmap[i] = j;
	}

	GetModuleFileNameW(NULL, exe, HPATH_MAX);
	swprintf(cmd, HPATH_MAX + 64, L"\"%ls\" --fork-child %llx", exe,
		 (unsigned long long)(uintptr_t)map);
	err = spawn(exe, cmd, NULL, inh, ninh, NULL, CREATE_SUSPENDED, &pi);
	if (err) {
		UnmapViewOfFile(s);
		CloseHandle(map);
		return err == ERROR_NOT_ENOUGH_MEMORY ? V4_ENOMEM : V4_EAGAIN;
	}

	{
		uint16_t child = new_gpid(pi.dwProcessId, 1);

		s->my_gpid = child;
		s->par_gpid = my_gpid;
		s->par_hpid = GetCurrentProcessId();
		s->alt_gpid = alt_gpid;
		UnmapViewOfFile(s);
		CloseHandle(map);
		job_adopt(pi.hProcess);
		ResumeThread(pi.hThread);
		CloseHandle(pi.hThread);
		kids[nkids].g = child;
		kids[nkids].pid = pi.dwProcessId;
		kids[nkids].h = pi.hProcess;
		nkids++;
		trace_multi = 1;
		R[0] = child;
		PC += 2;
	}
	return 0;
}

static void crt_bind_stdio(void)
{
	static const DWORD which[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
	int i;

	for (i = 0; i < 3; i++) {
		HANDLE h = gf_host_handle(gfd[i], i > 0), d;
		int fd;

		if (!h || h == INVALID_HANDLE_VALUE) continue;
		SetStdHandle(which[i], h);
		if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d,
				     0, FALSE, DUPLICATE_SAME_ACCESS))
			continue;
		fd = _open_osfhandle((intptr_t)d, _O_BINARY);
		if (fd < 0) { CloseHandle(d); continue; }
		if (fd != i) {
			_dup2(fd, i);
			_close(fd);
		}
	}
}

int fork_child_main(const wchar_t *arg)
{
	HANDLE map = (HANDLE)(uintptr_t)wcstoull(arg, NULL, 16);
	struct gfile *objs[V4_NOFILE] = {0};
	struct fstate *s;
	int i, have_syms = 0;

	s = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, 0);
	if (!s || s->magic != FORK_MAGIC || s->total < sizeof *s) return -1;
	memcpy(R, s->R, sizeof R);
	fN = s->fN; fZ = s->fZ; fV = s->fV; fC = s->fC; fT = s->fT;
	fault_addr = s->fault_addr; fault_valid = s->fault_valid;
	memcpy(ac, s->ac, sizeof ac);
	fps = s->fps; fec = s->fec; fea = s->fea;
	fpN = s->fpN; fpZ = s->fpZ; fpV = s->fpV; fpC = s->fpC;
	mem_brk = s->mem_brk;
	stack_lo = s->stack_lo;
	mem_text_end = s->mem_text_end;
	mem_data_base = s->mem_data_base;
	memcpy(sigtab, s->sigtab, sizeof sigtab);
	prof_buf = s->prof_buf; prof_len = s->prof_len;
	prof_off = s->prof_off; prof_scale = s->prof_scale;
	trace = s->trace; crash_trace = s->crash_trace;
	stop_at_exec = s->stop_at_exec; host_enabled = s->host_enabled;
	tty_crmod = s->tty_crmod; tz_comp = s->tz_comp;
	my_gpid = s->my_gpid; par_gpid = s->par_gpid; alt_gpid = s->alt_gpid;
	par_hpid = s->par_hpid;
	ipc_join_session(s->session);
	g_uid = s->g_uid; g_ruid = s->g_ruid; g_gid = s->g_gid; g_rgid = s->g_rgid;
	g_nice = s->g_nice;
	time_off = (long)s->time_off;
	time_shift = (long)s->time_shift;
	wcscpy(g_root, s->root);
	snprintf(g_cwd, sizeof g_cwd, "%s", s->cwd);
	memcpy(mem, s->mem, sizeof mem);

	memset(&img, 0, sizeof img);
	img.magic = s->img_magic; img.ts = s->img_ts; img.ds = s->img_ds;
	img.bs = s->img_bs; img.initial_sp = s->img_sp;
	img.dbase = s->img_dbase; img.image_end = s->img_end;
	img.path = s->img_path[0] ? strdup(s->img_path) : NULL;
	img.argc = s->img_argc;

	if (s->img_argv_len > 0 &&
	    s->img_argv_off <= s->total &&
	    s->img_argv_len <= s->total - s->img_argv_off) {
		img.argv = malloc(s->img_argv_len);
		if (img.argv) {
			memcpy(img.argv, (uint8_t *)s + s->img_argv_off, s->img_argv_len);
			img.argv_len = s->img_argv_len;
		} else {
			img.argc = 0;
			img.argv_len = 0;
		}
	} else {
		img.argc = 0;
		img.argv_len = 0;
	}

	for (i = 0; i < s->nobj && i < V4_NOFILE; i++) {
		struct fobj *o = &s->obj[i];
		struct gfile *f = gf_new(o->kind);

		if (!f) continue;
		f->rd = o->rd; f->wr = o->wr;
		f->st = o->st;
		if (o->kind == GF_FILE || o->kind == GF_PIPE) {
			f->h = (HANDLE)(uintptr_t)o->h;
		} else if (o->kind == GF_MEM) {
			f->buf = malloc(o->len ? o->len : 1);
			if (f->buf) memcpy(f->buf, (uint8_t *)s + o->off, o->len);
			f->len = o->len;
			f->pos = o->pos;
		}
		objs[i] = f;
	}
	for (i = 0; i < V4_NOFILE; i++) {
		int k = s->fdmap[i];

		gfd[i] = NULL;
		if (k >= 0 && k < V4_NOFILE && objs[k]) {
			gfd[i] = objs[k];
			objs[k]->refs++;
		}
	}
	{
		char tp[1024];
		snprintf(tp, sizeof tp, "%s", s->trace_path);
		if (s->sym_len > 0 &&
		    s->sym_off <= s->total &&
		    s->sym_len <= s->total - s->sym_off) {
			sym_load_buf((const uint8_t *)s + s->sym_off, s->sym_len);
			have_syms = 1;
		}
		UnmapViewOfFile(s);
		CloseHandle(map);
		if (tp[0]) trace_reopen_append(tp);
	}
	if (have_syms)
		hooks_load();
	is_child = 1;
	trace_multi = 1;
	crt_bind_stdio();
	return 0;
}

static uint64_t ft64(const FILETIME *f)
{
	return (uint64_t)f->dwHighDateTime << 32 | f->dwLowDateTime;
}

uint16_t decode_exit(DWORD c)
{
	if ((c & 0xFFFFFF00u) == V4_SIGEXIT_BASE) return (uint16_t)(c & 0377);
	switch (c) {
	case 0xC000013Au: return V4_SIGINT;
	case 0xC0000005u: case 0xC00000FDu: return V4_SIGSEG;
	case 0xC000001Du: case 0xC0000096u: return V4_SIGINS;
	case 0xC0000094u: case 0xC000008Eu: case 0xC0000091u: return V4_SIGFPT;
	case 0x80000002u: return V4_SIGBUS;
	case 0x80000003u: return V4_SIGTRC;
	}
	if (c >= 0xC0000000u) return V4_SIGKIL;
	return (uint16_t)((c & 0377) << 8);
}

int do_wait(uint16_t *g, uint16_t *status)
{
	HANDLE hs[MAXKIDS];
	int i, r;
	DWORD code = 0;
	FILETIME c0, e0, k0, u0;

	if (nkids == 0) return V4_ECHILD;
	for (i = 0; i < nkids; i++) hs[i] = kids[i].h;
	r = wait_interruptible(hs, nkids, INFINITE);
	if (r < 0) return -1;
	if (r < (int)WAIT_OBJECT_0 || r >= (int)WAIT_OBJECT_0 + nkids) return V4_ECHILD;
	i = r - WAIT_OBJECT_0;
	GetExitCodeProcess(kids[i].h, &code);
	if (GetProcessTimes(kids[i].h, &c0, &e0, &k0, &u0)) {
		child_ticks_user += ft64(&u0) * 60 / 10000000;
		child_ticks_sys += ft64(&k0) * 60 / 10000000;
	}
	CloseHandle(kids[i].h);
	*g = kids[i].g;
	*status = decode_exit(code);

	if ((*status >= V4_SIGQIT && *status <= V4_SIGFPT) ||
	    (*status >= V4_SIGBUS && *status < V4_NSIG))
		*status |= 0200;
	kids[i] = kids[--nkids];
	return 0;
}

int do_kill(uint16_t g, int sig)
{
	DWORD pid = 0;
	HANDLE h = NULL;
	int i, own = 0;

	for (i = 0; i < nkids; i++)
		if (kids[i].g == g) { pid = kids[i].pid; h = kids[i].h; }
	if (!pid && g == my_gpid) pid = GetCurrentProcessId();
	if (!pid && g == par_gpid && par_hpid) pid = par_hpid;
	if (!pid && g > 1 && ipc_exists(g) && (host_enabled || ipc_in_session(g))) pid = g;
	if (!pid) return V4_ESRCH;
	if (sig <= 0 || sig >= V4_NSIG) return 0;

	if (pid == GetCurrentProcessId()) {
		if (sig == V4_SIGKIL) exit_by_signal(sig);
		InterlockedOr(&sig_pending, 1L << sig);
		return 0;
	}
	if (sig == V4_SIGKIL) {
		if (!h) {
			h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
			own = 1;
		}
		if (!h) return GetLastError() == ERROR_INVALID_PARAMETER ? V4_ESRCH : V4_EPERM;
		i = TerminateProcess(h, V4_SIGEXIT(V4_SIGKIL));
		if (own) CloseHandle(h);
		return i ? 0 : V4_EPERM;
	}
	return ipc_send(pid, sig) == 0 ? 0 : V4_ESRCH;
}

static int append_quoted(wchar_t *out, size_t *o, size_t cap, const char *arg)
{
	wchar_t w[4096];
	const wchar_t *p;
	int quote;

	if (utf8_to_w(arg, w, 4096) < 0) return -1;
	quote = !w[0] || wcspbrk(w, L" \t\n\v\"") != NULL;
	if (*o && *o + 1 < cap) out[(*o)++] = L' ';
	if (quote && *o + 1 < cap) out[(*o)++] = L'"';
	for (p = w; ; p++) {
		size_t bs = 0, k;

		while (*p == L'\\') { bs++; p++; }
		if (!*p) {
			for (k = 0; k < (quote ? bs * 2 : bs); k++)
				if (*o + 1 < cap) out[(*o)++] = L'\\';
			break;
		}
		if (*p == L'"') {
			for (k = 0; k < bs * 2 + 1; k++)
				if (*o + 1 < cap) out[(*o)++] = L'\\';
		} else {
			for (k = 0; k < bs; k++)
				if (*o + 1 < cap) out[(*o)++] = L'\\';
		}
		if (*o + 1 < cap) out[(*o)++] = *p;
	}
	if (quote && *o + 1 < cap) out[(*o)++] = L'"';
	out[*o] = 0;
	return *o + 1 < cap ? 0 : -1;
}

int host_search(const char *name, wchar_t *out)
{
	wchar_t w[1024];

	if (strchr(name, '/') || utf8_to_w(name, w, 1024) < 0) return -1;
	if (!SearchPathW(NULL, w, L".exe", HPATH_MAX, out, NULL)) return -1;
	return 0;
}

int host_spawn_and_exit(const wchar_t *prog, char **av, int na)
{
	static wchar_t cmd[32768];
	wchar_t pbuf[MAX_PATH + 8], cbuf[MAX_PATH + 8], hcwd[HPATH_MAX];
	const wchar_t *app = strip_verbatim(prog, pbuf, MAX_PATH + 8), *cwd = NULL;
	HANDLE std[3], inh[3], nul = NULL;
	SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
	PROCESS_INFORMATION pi;
	size_t o = 0;
	int i, ninh = 0;
	DWORD err, code = 0;

	cmd[0] = 0;
	if (na > 0 && av && av[0] && av[0][0]) {
		if (append_quoted(cmd, &o, 32768, av[0]) < 0) return V4_E2BIG;
	} else {
		char a0[HPATH_UTF8];
		w_to_utf8(app, a0, sizeof a0);
		if (append_quoted(cmd, &o, 32768, a0) < 0) return V4_E2BIG;
	}
	for (i = 1; i < na; i++)
		if (append_quoted(cmd, &o, 32768, av[i]) < 0) return V4_E2BIG;

	for (i = 0; i < 3; i++) {
		std[i] = gf_host_handle(gfd[i], i > 0);
		if (!std[i] || std[i] == INVALID_HANDLE_VALUE) {
			if (!nul) nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
						    FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
						    OPEN_EXISTING, 0, NULL);
			std[i] = nul;
		}
		ninh = add_handle(inh, ninh, std[i]);
	}
	if (gpath_map(g_cwd, hcwd) == HK_REAL) {
		DWORD a = GetFileAttributesW(hcwd);

		if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY))
			cwd = strip_verbatim(hcwd, cbuf, MAX_PATH + 8);
	}

	fflush(NULL);
	proxy_mode = 1;
	err = spawn(app, cmd, cwd, inh, ninh, std, CREATE_SUSPENDED, &pi);
	if (err) {
		proxy_mode = 0;
		if (nul) CloseHandle(nul);
		return win_errno(err);
	}
	proxy_child = pi.hProcess;
	job_adopt(pi.hProcess);
	ResumeThread(pi.hThread);
	CloseHandle(pi.hThread);
	if (nul) CloseHandle(nul);

	for (i = 0; i < V4_NOFILE; i++) {
		gf_unref(gfd[i]);
		gfd[i] = NULL;
	}
	WaitForSingleObject(pi.hProcess, INFINITE);
	GetExitCodeProcess(pi.hProcess, &code);
	ExitProcess(code);
}
