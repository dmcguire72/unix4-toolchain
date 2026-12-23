#include "win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

volatile long sig_pending;
jmp_buf trap_jb;
int is_child;

HANDLE sig_event;
volatile LONG proxy_mode;
HANDLE proxy_child;

static HANDLE main_thread;
static HANDLE ipc_map, ipc_ev;
static volatile LONG *ipc_mask;

static void ipc_name(wchar_t *out, size_t n, const wchar_t *what, DWORD pid)
{
	swprintf(out, n, L"Local\\v4win-%ls-%lu", what, (unsigned long)pid);
}

V4_NORETURN void exit_by_signal(int g)
{
	if (trace & TR_SYS) tr_line("+++ killed by %s +++", trace_signame(g));
	tty_restore();
	fflush(NULL);
	ExitProcess(V4_SIGEXIT(g));
}

void post_signal(int g)
{
	uint16_t h;

	if (g <= 0 || g >= V4_NSIG) return;
	if (g == V4_SIGKIL) exit_by_signal(g);
	h = sigtab[g];
	if (h & 1) return;
	if (h == 0) exit_by_signal(g);
	InterlockedOr(&sig_pending, 1L << g);
	SetEvent(sig_event);
	CancelSynchronousIo(main_thread);
}

int sig_interrupted(void)
{
	return sig_pending != 0;
}

static BOOL WINAPI ctrl_handler(DWORD ev)
{
	int g;

	switch (ev) {
	case CTRL_C_EVENT: g = V4_SIGINT; break;
	case CTRL_BREAK_EVENT: g = V4_SIGQIT; break;
	default: g = V4_SIGHUP; break;
	}
	if (proxy_mode) return TRUE;
	post_signal(g);
	return TRUE;
}

static DWORD WINAPI ipc_thread(LPVOID unused)
{
	(void)unused;
	for (;;) {
		LONG m;
		int g;

		if (WaitForSingleObject(ipc_ev, INFINITE) != WAIT_OBJECT_0) return 0;
		m = InterlockedExchange(ipc_mask, 0);
		for (g = 1; g < V4_NSIG; g++) {
			if (!(m & (1L << g))) continue;
			if (proxy_mode) {
				TerminateProcess(proxy_child, V4_SIGEXIT(g));
				continue;
			}
			post_signal(g);
		}
	}
}

int ipc_send(DWORD pid, int g)
{
	wchar_t nm[64];
	HANDLE m, e;
	volatile LONG *p;

	ipc_name(nm, 64, L"sig", pid);
	m = OpenFileMappingW(FILE_MAP_WRITE, FALSE, nm);
	if (!m) return -1;
	p = MapViewOfFile(m, FILE_MAP_WRITE, 0, 0, sizeof(LONG));
	if (!p) { CloseHandle(m); return -1; }
	InterlockedOr(p, 1L << g);
	UnmapViewOfFile((void *)p);
	CloseHandle(m);
	ipc_name(nm, 64, L"sigev", pid);
	e = OpenEventW(EVENT_MODIFY_STATE, FALSE, nm);
	if (!e) return -1;
	SetEvent(e);
	CloseHandle(e);
	return 0;
}

static DWORD session;

void ipc_join_session(DWORD top)
{
	wchar_t nm[64];

	session = top;
	swprintf(nm, 64, L"Local\\v4win-sess-%lu-%lu", (unsigned long)top,
		 (unsigned long)GetCurrentProcessId());
	CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, nm);
}

DWORD ipc_session(void) { return session; }

int ipc_in_session(DWORD pid)
{
	wchar_t nm[64];
	HANDLE m;

	swprintf(nm, 64, L"Local\\v4win-sess-%lu-%lu", (unsigned long)session,
		 (unsigned long)pid);
	m = OpenFileMappingW(FILE_MAP_READ, FALSE, nm);
	if (!m) return 0;
	CloseHandle(m);
	return 1;
}

int ipc_exists(DWORD pid)
{
	wchar_t nm[64];
	HANDLE m;

	ipc_name(nm, 64, L"sig", pid);
	m = OpenFileMappingW(FILE_MAP_READ, FALSE, nm);
	if (!m) return 0;
	CloseHandle(m);
	return 1;
}

void signals_init(void)
{
	wchar_t nm[64];
	DWORD pid = GetCurrentProcessId();
	HANDLE t;

	DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(),
			&main_thread, 0, FALSE, DUPLICATE_SAME_ACCESS);
	sig_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	SetConsoleCtrlHandler(ctrl_handler, TRUE);

	ipc_name(nm, 64, L"sig", pid);
	ipc_map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 4096, nm);
	ipc_name(nm, 64, L"sigev", pid);
	ipc_ev = CreateEventW(NULL, FALSE, FALSE, nm);
	if (ipc_map && ipc_ev) {
		ipc_mask = MapViewOfFile(ipc_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(LONG));
		if (ipc_mask) {
			t = CreateThread(NULL, 64 * 1024, ipc_thread, NULL, 0, NULL);
			if (t) CloseHandle(t);
		}
	}
}

int wait_interruptible(HANDLE *hs, DWORD n, DWORD ms)
{
	HANDLE all[MAXIMUM_WAIT_OBJECTS];
	DWORD i, r, start = GetTickCount();

	if (n + 1 > MAXIMUM_WAIT_OBJECTS) n = MAXIMUM_WAIT_OBJECTS - 1;
	for (i = 0; i < n; i++) all[i] = hs[i];
	all[n] = sig_event;
	for (;;) {
		DWORD left = ms;

		if (sig_interrupted()) return -1;
		if (ms != INFINITE) {
			DWORD el = GetTickCount() - start;

			if (el >= ms) return WAIT_TIMEOUT;
			left = ms - el;
		}
		r = WaitForMultipleObjects(n + 1, all, FALSE, left);
		if (r == WAIT_OBJECT_0 + n) continue;
		return (int)r;
	}
}

void sig_set(int g, uint16_t h)
{
	(void)g; (void)h;
}

void exec_reset_signals(void)
{
	int g;

	for (g = 0; g < 64; g++) {
		if (sigtab[g] & 1) continue;
		sigtab[g] = 0;
	}
}

V4_NORETURN void die_by_sig(int g)
{
	if (!is_child && g >= V4_SIGINS && g != V4_SIGKIL) {
		static const char *const nm[V4_NSIG] = {
			0, 0, 0, 0, "illegal instruction", "trace/BPT trap",
			"IOT trap", "EMT trap", "floating exception", 0,
			"bus error / odd address", "segmentation violation",
			"bad system call"
		};
		static const char *const rn[8] = { "r0", "r1", "r2", "r3", "r4", "r5", "sp", "pc" };
		char inst[96];
		int i;

		fprintf(stderr, "v4win: %s (pc=%06o)\n", nm[g], PC);
		fprintf(stderr, "Registers:\n");
		for (i = 0; i < 8; i++)
			fprintf(stderr, "  %s: %06o\n", rn[i], R[i]);
		fprintf(stderr, "Flags: N=%d Z=%d V=%d C=%d\n", fN, fZ, fV, fC);
		disasm(PC, inst, sizeof inst);
		fprintf(stderr, "Instruction at PC: [%s]\n", inst);
	}
	if (g >= V4_SIGINS && g != V4_SIGKIL) {
		if (!crash_trace) {
			fprintf(stderr, "Use V4WIN_TRACE_STACK=1 (or -b) for a stack trace\n");
		} else {
			if (is_child)
				fprintf(stderr, "v4win: pid %u: signal %d (pc=%06o)\n",
					cur_gpid(), g, PC);
			trace_backtrace();
		}
	}
	dump_write(g);
	exit_by_signal(g);
}

static void deliver(int g)
{
	uint16_t h = sigtab[g];
	if (trace & TR_SYS) {
		if (h & 1) tr_line("--- %s ignored {pc=%06o} ---", trace_signame(g), PC);
		else if (h) tr_line("--- %s {pc=%06o} -> handler 0%o ---",
				    trace_signame(g), PC, h);
		else tr_line("--- %s {pc=%06o} ---", trace_signame(g), PC);
	}
	if (h & 1) {
		fault_valid = 0;
		return;
	}
	if (h) {
		uint16_t old_pc = PC, old_ps = get_ps();
		fault_valid = 0;
		sigtab[g] = 0;
		SP -= 2; wrw(SP, old_ps);
		SP -= 2; wrw(SP, old_pc);
		PC = h;
		return;
	}
	die_by_sig(g);
}

V4_NORETURN void trap_sig(int g)
{
	if (sigtab[g] & 1) {
		int dev = g == V4_SIGBUS ? 0 : g == V4_SIGINS ? 1 :
		    g == V4_SIGTRC ? 2 : g == V4_SIGIOT ? 3 :
		    g == V4_SIGEMT ? 5 : g == V4_SIGSEG ? 9 : -1;

		if (dev >= 0) {
			fC = 1;
			R[0] = (uint16_t)(100 + dev);
		}
	}
	if (g == V4_SIGBUS || g == V4_SIGSEG)
		panel_addr_error();
	panel_mode = PANEL_KERNEL;
	deliver(g);
	panel_mode = PANEL_USER;
	longjmp(trap_jb, 1);
}

void check_signals(void)
{
	int g;

	for (g = 1; g < V4_NSIG; g++) {
		if (!(sig_pending & (1L << g))) continue;
		InterlockedAnd(&sig_pending, ~(1L << g));
		if (sigtab[g] & 1) continue;
		deliver(g);
		return;
	}
}

void prof_sample(void)
{
	uint16_t r0 = (uint16_t)(PC - prof_off) >> 1;
	uint32_t prod = (uint32_t)r0 * prof_scale;
	uint16_t r1 = (uint16_t)(prod >> 14);
	r1 = (r1 + 1) & ~1;
	if (r1 >= prof_len) return;
	r1 += prof_buf;
	if (!mem_u_ok(r1, 2, 1)) return;
	{
		uint16_t v = mem[r1] | mem[(uint16_t)(r1 + 1)] << 8;
		v++;
		mem[r1] = (uint8_t)v;
		mem[(uint16_t)(r1 + 1)] = v >> 8;
	}
}