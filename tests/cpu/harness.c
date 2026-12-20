#include "pdp11.h"

#include <stdlib.h>
#include <string.h>

#define ARENA_BASE  06000
#define ARENA_WORDS 64
#define MEM_TOP     0160000

jmp_buf trap_jb;
volatile v4_sigflag_t sig_pending;
int is_child;
int hooks_on;
uint16_t regdst_unused;

static jmp_buf hj;
static int trapped, trap_g, trap_sys;

void trap_sig(int g) { trapped = 1; trap_g = g; longjmp(hj, 1); }
void v4sys(int n) { trap_sys = 1; (void)n; trapped = 1; trap_g = 0; longjmp(hj, 1); }
void check_signals(void) {}
void trace_cpu(void) {}
void trace_ret(uint16_t s) { (void)s; }
void trace_call(uint16_t i, uint16_t t) { (void)i; (void)t; }
void trace_backtrace(void) {}
void tr_line(const char *f, ...) { (void)f; }
int  jsr_hook(uint16_t t) { (void)t; return 0; }
void prof_sample(void) {}
int  disasm(uint16_t pc, char *o, size_t n) { (void)pc; (void)o; (void)n; return 0; }

int regdst;
uint16_t ea;
uint32_t mem_brk, stack_lo, mem_text_end, mem_data_base;
void mem_fault(uint16_t a, int w) { (void)w; fault_addr = a; fault_valid = 1; trap_sig(V4_SIGSEG); }
void bus_fault(uint16_t a) { fault_addr = a; fault_valid = 1; trap_sig(V4_SIGBUS); }

static int vec_of(int g)
{
	if (trap_sys) return 034;
	switch (g) {
	case V4_SIGBUS: case V4_SIGSEG: return 04;
	case V4_SIGINS: return 010;
	case V4_SIGTRC: return 014;
	case V4_SIGIOT: return 020;
	case V4_SIGEMT: return 030;
	case V4_SIGFPT: return 0244;
	}
	return 0777;
}

static unsigned long oct(char **p)
{
	char *e;
	unsigned long v = strtoul(*p, &e, 8);

	*p = e;
	return v;
}

static void putword(uint8_t *m, unsigned a, unsigned v)
{
	m[a] = v; m[a + 1] = v >> 8;
}

int main(void)
{
	static char line[16384];
	static uint8_t snap[V4_MEM_LOGICAL];

	mem_text_end = 0;
	mem_data_base = 0;
	mem_brk = MEM_TOP;
	stack_lo = 0200000;

	while (fgets(line, sizeof line, stdin)) {
		char *p = line;
		unsigned long id, ipc, nw, ps, i;
		int kind;

		if (*p != 'C') continue;
		p++;
		id = oct(&p); ipc = oct(&p); nw = oct(&p);

		for (i = 0; i < MEM_TOP; i += 2) putword(mem, i, 04);
		memset(mem + MEM_TOP, 0, V4_MEM_LOGICAL - MEM_TOP);
		{
			static const unsigned vh[][2] = {
				{04, 070000}, {010, 070100}, {014, 070200}, {020, 070300},
				{030, 070400}, {034, 070500}, {0244, 070600}};
			for (i = 0; i < 7; i++) {
				putword(mem, vh[i][0], vh[i][1]);
				putword(mem, vh[i][0] + 2, 0340);
				putword(mem, vh[i][1], 0);
			}
		}
		for (i = 0; i < nw; i++) putword(mem, ipc + 2 * i, oct(&p));
		putword(mem, ipc + 2 * nw, 0104000);
		for (i = 0; i < 8; i++) R[i] = 0;
		for (i = 0; i < 6; i++) R[i] = oct(&p);
		SP = oct(&p);
		ps = oct(&p);
		for (i = 0; i < ARENA_WORDS; i++)
			putword(mem, ARENA_BASE + 2 * i, oct(&p));
		PC = ipc;
		set_ps_cc(ps);
#ifdef HAVE_TBIT
		fT = (ps >> 4) & 1;
#endif
		memcpy(snap, mem, sizeof snap);

		trapped = trap_sys = 0;
		fault_valid = 0;
		if (setjmp(hj) == 0)
			step();
		kind = trapped ? vec_of(trap_g) : -1;

		if (kind < 0) printf("R %lo N ", id);
		else printf("R %lo %o ", id, kind);
		printf("%06o", PC);
		for (i = 0; i < 7; i++) printf(" %06o", R[i]);
		ps = fN << 3 | fZ << 2 | fV << 1 | fC;
#ifdef HAVE_TBIT
		ps |= fT << 4;
#endif
		printf(" %02o", (unsigned)ps);
		if (fault_valid) printf(" %06o", fault_addr);
		else printf(" -");
		for (i = 0; i < ARENA_WORDS; i++)
			printf(" %06o", mem[ARENA_BASE + 2 * i] |
			       mem[ARENA_BASE + 2 * i + 1] << 8);
		{
			int n = 0;
			unsigned a;

			printf(" W");
			for (a = 0; a < MEM_TOP; a += 2) {
				if (a >= ARENA_BASE && a < ARENA_BASE + 2 * ARENA_WORDS)
					continue;
				if (memcmp(mem + a, snap + a, 2)) n++;
			}
			printf(" %d", n);
			for (a = 0; a < MEM_TOP && n; a += 2) {
				if (a >= ARENA_BASE && a < ARENA_BASE + 2 * ARENA_WORDS)
					continue;
				if (memcmp(mem + a, snap + a, 2))
					printf(" %o:%o", a, mem[a] | mem[a + 1] << 8);
			}
		}
		printf("\n");
	}
	return 0;
}
