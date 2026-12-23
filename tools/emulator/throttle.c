#include "pdp11.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

#define CYCLE_NS	980
#define CORE_NS		680
#define QUANTUM_NS	2000000
#define SLACK_NS	20000000

int slow_mode;

static uint32_t pending_ns;
static uint64_t deadline_ns;

static const uint8_t refs[8] = { 0, 1, 1, 2, 1, 2, 2, 3 };

static uint32_t inst_ns(uint16_t ir)
{
	int top = ir >> 12;
	int sm = (ir >> 9) & 7, dm = (ir >> 3) & 7;
	int op = (ir >> 6) & 077;
	uint32_t src = refs[sm] * CYCLE_NS, dst = refs[dm] * CYCLE_NS;
	uint32_t rmw = dm ? CYCLE_NS : 0;
	uint32_t t = 300 + CORE_NS;

	switch (top) {
	case GRP_MOV:  case GRP_MOVB:
	case GRP_CMP:  case GRP_CMPB:
	case GRP_BIT:  case GRP_BITB:
		return t + src + dst;
	case GRP_BIC:  case GRP_BICB:
	case GRP_BIS:  case GRP_BISB:
	case GRP_ADD:  case GRP_SUB:
		return t + src + dst + rmw;
	case GRP_EIS:
		switch ((ir >> 9) & 7) {
		case EIS_MUL:	return 3300 + CORE_NS + dst;
		case EIS_DIV:	return 7200 + CORE_NS + dst;
		case EIS_ASH:
		case EIS_ASHC:	return 750 + CORE_NS + dst;
		case EIS_SOB:	return 750 + CORE_NS;
		default:	return t + dst + rmw;
		}
	case GRP_FP: {
		int fop = (ir >> 8) & 017;
		uint32_t mref = dm ? (fps & FPS_FD ? 4 : 2) * CYCLE_NS : 0;

		if (fop == 0) return 1000 + CORE_NS + dst;
		if (fop == 1 || fop == 011) return 7000 + CORE_NS + mref;
		if (fop == 2 || fop == 3) return 7000 + CORE_NS + mref;
		if (fop == 4 || fop == 6) return 4000 + CORE_NS + mref;
		return 2000 + CORE_NS + mref;
	}
	}

	if ((ir & 0177000) == OP_EMT)
		return 2250 + CORE_NS + 4 * CYCLE_NS;
	if ((ir >= 0400 && ir < BRANCH_JSR_LIMIT) ||
	    (top == 010 && (ir & 077777) < 04000))
		return 600 + CORE_NS;
	if (top == 0) {
		if ((ir & OP_JSR_MASK) == OP_JSR_VAL)
			return 1500 + 2 * CORE_NS + (dst ? dst - CYCLE_NS : 0);
		if ((ir >> 6) == MISC_GRP_JMP)
			return 600 + CORE_NS + (dst ? dst - CYCLE_NS : 0);
		if ((ir >> 6) == MISC_GRP_RTS)
			return dm ? 600 + CORE_NS : 1200 + 2 * CORE_NS;
	}
	if (op == SOP_TST)
		return t + dst;
	if (op == SOP_MFPI || op == SOP_MTPI)
		return 1200 + CORE_NS + dst + CYCLE_NS;
	return t + dst + rmw;
}

#ifdef _WIN32
static uint64_t now_ns(void)
{
	LARGE_INTEGER c, f;

	QueryPerformanceCounter(&c);
	QueryPerformanceFrequency(&f);
	return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000000u +
	       (uint64_t)(c.QuadPart % f.QuadPart) * 1000000000u / f.QuadPart;
}

static void sleep_ns(uint64_t ns)
{
	static HANDLE timer;
	LARGE_INTEGER due;

	if (!timer)
		timer = CreateWaitableTimerExW(NULL, NULL, 0x00000002,
					       TIMER_ALL_ACCESS);
	due.QuadPart = -(LONGLONG)(ns / 100);
	if (timer && SetWaitableTimer(timer, &due, 0, NULL, NULL, FALSE))
		WaitForSingleObject(timer, INFINITE);
	else
		Sleep((DWORD)(ns / 1000000));
}
#else
static uint64_t now_ns(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint64_t)t.tv_sec * 1000000000u + t.tv_nsec;
}

static void sleep_ns(uint64_t ns)
{
	struct timespec d = { ns / 1000000000u, ns % 1000000000u };

	nanosleep(&d, NULL);
}
#endif

void throttle_flush(void)
{
	uint64_t now;

	if (!slow_mode)
		return;
	now = now_ns();
	if (now > deadline_ns + SLACK_NS)
		deadline_ns = now;
	deadline_ns += pending_ns;
	pending_ns = 0;
	if (deadline_ns > now)
		sleep_ns(deadline_ns - now);
}

void throttle_inst(uint16_t ir)
{
	pending_ns += inst_ns(ir);
	if (pending_ns >= QUANTUM_NS)
		throttle_flush();
}
