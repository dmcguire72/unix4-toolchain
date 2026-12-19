#include "win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <shellapi.h>

extern int opt_uid;
void signals_init(void);

static UINT saved_out_cp;

static void restore_console(void)
{
	tty_restore();
	if (saved_out_cp) SetConsoleOutputCP(saved_out_cp);
}

static void run_program(void)
{
	setjmp(trap_jb);
	run_cpu();
}

static void usage(const char *argv0)
{
	fprintf(stderr,
		"usage: %s [-r root] [--chdir dir] [--here] [--no-host] [--uid N]\n"
		"          [-x] [-s] [-t] [-F] [-f] [-b] [-T] [-o file] prog args...\n"
		"  -r root     directory that is the guest's / (default: %%V4WIN_ROOT%%, or sys\\ next to the exe)\n"
		"  --chdir d   start in guest dir d (a /guest/path or a Windows path)\n"
		"  --here      start in the current Windows directory, seen as /host/<drive>/...\n"
		"  --no-host   never hand exec() of a non-V4 file to Windows\n"
		"  --uid N     guest user id (default: 0 if elevated, else 1)\n"
		"  -s  trace system calls     -t  trace instructions     -F  trace FP\n"
		"  -f  trace function calls   -b  stack trace on crash   -T  all traces\n"
		"  -x  print the first exec() and stop      -o file  write traces to file\n"
		"drives appear as /host/c, /host/d, ...  (C:\\Users\\me is /host/c/Users/me)\n"
		"env: V4WIN_TRACE_{CPU,SYS,FPU,FUNC,STACK,ALL}=1  V4WIN_TRACE_FILE=path\n",
		argv0);
}

static char *to_utf8(const wchar_t *w)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
	char *s = malloc(n > 0 ? n : 1);

	if (s) WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
	return s;
}

static int envflag(const char *name)
{
	const char *e = getenv(name);

	return e && !strcmp(e, "1");
}

static int default_root(wchar_t *out)
{
	wchar_t exe[HPATH_MAX], *sl;
	const wchar_t *e = _wgetenv(L"V4WIN_ROOT");

	if (e && *e) { wcsncpy(out, e, HPATH_MAX - 1); out[HPATH_MAX - 1] = 0; return 0; }
	GetModuleFileNameW(NULL, exe, HPATH_MAX);
	sl = wcsrchr(exe, L'\\');
	if (!sl) return -1;
	wcscpy(sl + 1, L"sys");
	if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return -1;
	wcscpy(out, exe);
	return 0;
}

static int run_host(const wchar_t *hp, int argc, char **argv)
{
	int e = host_spawn_and_exit(hp, argv, argc);

	fprintf(stderr, "v4win: cannot run host program: error %d\n", e);
	return 2;
}

int main(void)
{
	int wargc, i, ai = 1, here = 0;
	wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
	char **argv;
	wchar_t root_w[HPATH_MAX] = L"", prog_w[HPATH_MAX];
	const char *chdir_to = NULL;
	char gabs[GPATH_MAX];
	const char *prog;
	int have_root = 0, load_res;

	if (!wargv) return 2;
	argv = calloc(wargc + 1, sizeof *argv);
	for (i = 0; i < wargc; i++) argv[i] = to_utf8(wargv[i]);

	if (wargc >= 3 && !wcscmp(wargv[1], L"--fork-child")) {
		signals_init();
		syscalls_init();
		if (fork_child_main(wargv[2]) != 0) {
			fprintf(stderr, "v4win: bad fork state\n");
			return 99;
		}
		run_program();
		return 0;
	}

	if (envflag("V4WIN_TRACE_CPU")) trace |= TR_CPU;
	if (envflag("V4WIN_TRACE_SYS")) trace |= TR_SYS;
	if (envflag("V4WIN_TRACE_FPU")) trace |= TR_FPU;
	if (envflag("V4WIN_TRACE_FUNC")) trace |= TR_FUNC;
	if (envflag("V4WIN_TRACE_STACK")) crash_trace = 1;
	if (envflag("V4WIN_TRACE_ALL")) { trace |= TR_ALL; crash_trace = 1; }
	if (envflag("V4WIN_STOP_AT_EXEC")) stop_at_exec = 1;
	{
		const char *tf = getenv("V4WIN_TRACE_FILE");

		if (tf && *tf) trace_open(tf);
	}

	while (ai < wargc && argv[ai][0] == '-') {
		const char *o = argv[ai];

		if (!strcmp(o, "-r") && ai + 1 < wargc) {
			wcsncpy(root_w, wargv[ai + 1], HPATH_MAX - 1);
			have_root = 1;
			ai += 2;
		} else if (!strcmp(o, "--chdir") && ai + 1 < wargc) {
			chdir_to = argv[ai + 1];
			ai += 2;
		} else if (!strcmp(o, "--here"))                  { here = 1; ai++; }
		else if   (!strcmp(o, "--host"))                  { if (host_enabled == 0) host_enabled = 1; ai++; }
		else if   (!strcmp(o, "--no-host"))               { host_enabled = -1; ai++; }
		else if   (!strcmp(o, "--uid") && ai + 1 < wargc) { opt_uid = atoi(argv[ai + 1]); ai += 2; }
		else if   (!strcmp(o, "-x"))                      { stop_at_exec = 1; ai++; }
		else if   (!strcmp(o, "-t"))                      { trace |= TR_CPU; ai++; }
		else if   (!strcmp(o, "-s"))                      { trace |= TR_SYS; ai++; }
		else if   (!strcmp(o, "-F"))                      { trace |= TR_FPU; ai++; }
		else if   (!strcmp(o, "-f") || 
				   !strcmp(o, "--trace-func"))            { trace |= TR_FUNC; ai++; }
		else if   (!strcmp(o, "-b") ||
		           !strcmp(o, "--backtrace"))             { crash_trace = 1; ai++; }
		else if   (!strcmp(o, "-T"))                      { trace |= TR_ALL; crash_trace = 1; ai++; }
		else if   (!strcmp(o, "-o") && ai + 1 < wargc)    { trace_open(argv[ai + 1]); ai += 2; }
		else break;
	}
	if (ai >= wargc) { usage(argv[0]); return 2; }

	if (!have_root && default_root(root_w) < 0) {
		fprintf(stderr, "v4win: no guest root: use -r <dir> or set V4WIN_ROOT\n");
		return 2;
	}
	if (set_root(root_w) < 0) {
		fprintf(stderr, "v4win: invalid root directory: %ls\n", root_w);
		return 2;
	}

	saved_out_cp = GetConsoleOutputCP();
	if (saved_out_cp) SetConsoleOutputCP(CP_UTF8);
	atexit(restore_console);
	files_init_std();
	signals_init();
	syscalls_init();

	if (here) {
		wchar_t cwd[HPATH_MAX];

		if (GetCurrentDirectoryW(HPATH_MAX, cwd) && gpath_from_host(cwd, gabs, sizeof gabs) == 0)
			snprintf(g_cwd, sizeof g_cwd, "%s", gabs);
	}
	if (chdir_to) {
		char t[GPATH_MAX];
		struct vstat st;

		if (chdir_to[0] == '/') {
			if (gpath_abs(chdir_to, t) < 0) t[0] = 0;
		} else {
			wchar_t w[HPATH_MAX];

			if (utf8_to_w(chdir_to, w, HPATH_MAX) < 0 ||
			    (strchr(chdir_to, ':') == NULL && strchr(chdir_to, '\\') == NULL)) {
				char r[GPATH_MAX];

				snprintf(r, sizeof r, "/%s", chdir_to);
				if (gpath_abs(r, t) < 0) t[0] = 0;
			} else if (gpath_from_host(w, t, sizeof t) < 0) {
				t[0] = 0;
			}
		}
		if (!t[0] || vstat_path(t, &st) != 0 || !(st.mode & 040000)) {
			fprintf(stderr, "v4win: cannot chdir to %s\n", chdir_to);
			return 2;
		}
		snprintf(g_cwd, sizeof g_cwd, "%s", t);
	}

	prog = argv[ai];
	prog_w[0] = 0;
	{
		wchar_t w[HPATH_MAX], full[HPATH_MAX];
		DWORD a;
		int mapped = 0;

		if (prog[0] == '/') {
			if (gpath_abs(prog, gabs) == 0 && gpath_map(gabs, prog_w) == HK_REAL) mapped = 1;
		} else if (utf8_to_w(prog, w, HPATH_MAX) >= 0 &&
			   (a = GetFileAttributesW(w)) != INVALID_FILE_ATTRIBUTES &&
			   !(a & FILE_ATTRIBUTE_DIRECTORY) &&
			   GetFullPathNameW(w, HPATH_MAX, full, NULL)) {
			if (full[0] == L'\\' && full[1] == L'\\') swprintf(prog_w, HPATH_MAX, L"\\\\?\\UNC\\%ls", full + 2);
			else swprintf(prog_w, HPATH_MAX, L"\\\\?\\%ls", full);
			mapped = 1;
		}
		if (!mapped && !strchr(prog, '/') && !strchr(prog, '\\')) {
			static const char *dirs[] = { "/bin/", "/usr/bin/" };
			char cand[GPATH_MAX];
			wchar_t hc[HPATH_MAX];

			for (i = 0; i < 2 && !mapped; i++) {
				snprintf(cand, sizeof cand, "%s%s", dirs[i], prog);
				if (gpath_map(cand, hc) == HK_REAL &&
				    GetFileAttributesW(hc) != INVALID_FILE_ATTRIBUTES) {
					wcscpy(prog_w, hc);
					mapped = 1;
				}
			}
		}
		if (!mapped) {
			if (host_search(prog, prog_w) == 0 && host_enabled >= 0)
				return run_host(prog_w, wargc - ai, argv + ai);
			fprintf(stderr, "v4win: cannot find %s\n", prog);
			return 2;
		}
	}

	load_res = load_image(prog_w, wargc - ai, argv + ai);
	if (load_res == 0) {
		if (trace & TR_SYS)
			tr_line("--- loaded %s (argc=%d) ---", prog, wargc - ai);
		run_program();
		return 0;
	}
	if (load_errno == V4_ENOEXEC && host_enabled >= 0) {
		if (trace & TR_SYS)
			tr_line("v4win: %s is not a PDP-11 binary, handing off to Windows", prog);
		return run_host(prog_w, wargc - ai, argv + ai);
	}
	fprintf(stderr, "v4win: cannot load %s\n", prog);
	return 2;
}
