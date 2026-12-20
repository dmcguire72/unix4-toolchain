#include "pdp11.h"

#include <stdlib.h>
#include <stdarg.h>
#include <string.h>

int regdst;
uint16_t ea;

uint32_t mem_brk = 0200000;		/* end of data */
uint32_t stack_lo = 0200000;    /* bottom of stack segment */
uint32_t mem_text_end;			/* end of read-only text mapping */
uint32_t mem_data_base;			/* first byte of data segment */

#define USIZE	16			    /* param.h */
#define SSIZE	20
#define SINCR	20
#define MAXMEM	(32 * 32)
#define NSEG	8
#define TOP	0200000u

static inline int nseg(int n)
{
	return (n + 127) >> 7;
}

static int estabur_ok(int nt, int nd, int ns)
{
	if (nseg(nt) + nseg(nd) + nseg(ns) > NSEG)
		return 0;
	if (nt + nd + ns + USIZE > MAXMEM)
		return 0;
	return 1;
}

static inline int ss_blocks(void)
{
	return (int)((TOP - stack_lo) >> 6);
}

static inline int nd_blocks(void)
{
	return (int)((mem_brk - mem_data_base) >> 6);
}

void mem_reset(uint32_t image_end, uint32_t text_end, uint32_t data_base)
{
	mem_text_end = (text_end + 63) & ~63u;
	mem_data_base = data_base;
	mem_brk = (image_end + 63) & ~63u;
	stack_lo = TOP - SSIZE * 64;
}

int mem_sbreak(uint16_t arg)
{
    int nt = (int)(mem_text_end >> 6);
    int n = (int)(((uint32_t)arg + 63u) >> 6) - nseg(nt) * 128;
    uint32_t nb;
    if (n < 0)
        n = 0;
    if (!estabur_ok(nt, n, ss_blocks()))
        return V4_ENOMEM;
    nb = mem_data_base + (uint32_t)n * 64;
    if (nb > stack_lo || nb > TOP)
        return V4_ENOMEM;
    if (nb > mem_brk)
        memset(mem + mem_brk, 0, nb - mem_brk);
    mem_brk = nb;
    return 0;
}

static int stack_grow(void)
{
	if (!estabur_ok((int)(mem_text_end >> 6), nd_blocks(),
			ss_blocks() + SINCR))
		return 0;
	stack_lo -= SINCR * 64;
	return 1;
}

static inline int blk_mapped(uint32_t a, int w)
{
	if (a >= mem_brk && a < stack_lo)
		return 0;
	if (a >= mem_text_end && a < mem_data_base)
		return 0;
	if (w && a < mem_text_end)
		return 0;
	return 1;
}

void mem_fault(uint16_t a, int w)
{
	if (a >= mem_brk && a < stack_lo) {
		for (;;) {
			uint32_t sp = SP;

			if (!(sp < stack_lo && sp >= mem_brk))
				break;
			if (!stack_grow())
				break;
			if (blk_mapped(a, w))
				return;
		}
	}
	fault_addr = a;
	fault_valid = 1;
	trap_sig(V4_SIGSEG);
}

void bus_fault(uint16_t a)
{
	fault_addr = a;
	fault_valid = 1;
	trap_sig(V4_SIGBUS);
}

int mem_u_ok(uint16_t a, uint32_t n, int w)
{
	uint32_t e = (uint32_t)a + n, b;

	if (n == 0)
		return 1;
	if (e > TOP)
		return 0;
	for (b = a & ~63u; b < e; b += 64)
		if (!blk_mapped(b, w))
			return 0;
	return 1;
}

int mem_u_str_ok(uint16_t a)
{
	uint32_t p = a;

	for (;;) {
		if (p >= TOP || !blk_mapped(p, 0))
			return 0;
		if (mem[p] == 0)
			return 1;
		p++;
	}
}

void mem_u_put8(uint16_t a, uint8_t v)
{
	if (blk_mapped(a, 1))
		mem[a] = v;
}

void mem_u_put16(uint16_t a, uint16_t v)
{
	if (a & 1)
		return;
	if (!blk_mapped(a, 1))
		return;
	mem[a] = (uint8_t)v;
	mem[a + 1] = v >> 8;
}

void die(const char *m, ...)
{
	fprintf(stderr, V4_PROG ": %s (pc=%06o)\n", m, PC);
	if (crash_trace)
		trace_backtrace();
	exit(99);
}
