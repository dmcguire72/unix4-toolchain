#include "pdp11.h"
#include "../frontpanel/v4panel.h"

#include <stdlib.h>

#ifndef _WIN32
#include <pthread.h>
#include <signal.h>
#include <time.h>
#endif

#define FRAME_MS	16
#define ERR_MS		100
#define DEAD_MS		200
#define NSLOTS		32
#define O_PRIV		V4P_PUBLIC_SIZE

#if defined(_MSC_VER)
#define ADD(p, v)	InterlockedExchangeAdd((volatile LONG *)(p), (v))
#define TAKE(p)		((uint32_t)InterlockedExchange((volatile LONG *)(p), 0))
static int cas(uint32_t *p, uint32_t old, uint32_t v)
{
	return (uint32_t)InterlockedCompareExchange((volatile LONG *)p, v, old) == old;
}
#else
#define ADD(p, v)	__atomic_fetch_add((p), (v), __ATOMIC_RELAXED)
#define TAKE(p)		__atomic_exchange_n((p), 0, __ATOMIC_RELAXED)
static int cas(uint32_t *p, uint32_t old, uint32_t v)
{
	return __atomic_compare_exchange_n(p, &old, v, 0, __ATOMIC_ACQ_REL,
					   __ATOMIC_RELAXED);
}
#endif

struct slot {
	uint32_t pid, beat, last_run, snap;
	uint32_t total, user, kernel;
	uint32_t abit[16], dbit[16];
};

struct priv {
	uint32_t last_pub, err_at, err_set;
	struct slot slot[NSLOTS];
	uint32_t order;
};

typedef char priv_fits[O_PRIV + sizeof(struct priv) <= V4P_FILE_SIZE ? 1 : -1];

volatile int panel_mode;

static v4panel map;
static struct priv *pv;
static struct slot *me;
static volatile int stop;
static int running;
#ifdef _WIN32
static HANDLE thread;
#else
static pthread_t thread;
#endif

static uint32_t now_ms(void)
{
#ifdef _WIN32
	LARGE_INTEGER c, f;

	QueryPerformanceCounter(&c);
	QueryPerformanceFrequency(&f);
	return (uint32_t)(c.QuadPart * 1000 / f.QuadPart);
#else
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (uint32_t)(t.tv_sec * 1000u + t.tv_nsec / 1000000);
#endif
}

static uint32_t my_pid(void)
{
#ifdef _WIN32
	return GetCurrentProcessId();
#else
	return (uint32_t)getpid();
#endif
}

static uint32_t ctl(unsigned off)
{
	return V4P_LOAD(v4p_u32(map.base, off));
}

static int alive(const struct slot *s, uint32_t now)
{
	return s->pid && (int32_t)(now - s->beat) < DEAD_MS;
}

static struct slot *claim(void)
{
	uint32_t pid = my_pid(), now = now_ms();
	int i;

	for (i = 0; i < NSLOTS; i++) {
		struct slot *s = &pv->slot[i];
		uint32_t old = s->pid;

		if (alive(s, now) || !cas(&s->pid, old, pid)) continue;
		memset((uint8_t *)s + sizeof s->pid, 0, sizeof *s - sizeof s->pid);
		s->beat = now;
		return s;
	}
	return NULL;
}

static uint16_t display_word(void)
{
	uint16_t a = (uint16_t)ctl(V4P_O_SWITCHES);

	if (!(a & 1)) return 0;
	a--;
	if (mem_unmapped(a)) return 0177777;
	return (uint16_t)(mem[a] | mem[a + 1] << 8);
}

static void mark_run(void)
{
	V4P_STORE(&me->last_run, ADD(&pv->order, 1) + 1);
}

static void sample(uint32_t now)
{
	int mode = panel_mode, i;
	uint16_t pc = PC, d = display_word();

	if (!me || me->pid != my_pid()) me = claim();
	if (!me) return;
	me->beat = now;
	me->snap = d;
	ADD(&me->total, 1);
	if (mode == PANEL_IDLE) return;
	mark_run();
	if (mode == PANEL_KERNEL) {
		ADD(&me->kernel, 1);
	} else {
		ADD(&me->user, 1);
		for (i = 0; i < 16; i++)
			if (pc >> i & 1) ADD(&me->abit[i], 1);
	}
	for (i = 0; i < 16; i++)
		if (d >> i & 1) ADD(&me->dbit[i], 1);
}

static uint8_t level(double x)
{
	return x <= 0 ? 0 : x >= 1 ? 255 : (uint8_t)(x * 255 + 0.5);
}

static void publish(uint32_t now, int closing)
{
	uint8_t lamp[V4P_NLAMPS] = {0};
	double busy = 0, user = 0, abit[16] = {0}, dbit[16] = {0};
	uint32_t seq, aknob, dknob, latest = 0, address = 0, data = 0;
	const struct slot *cur = NULL;
	int i, b;
	for (i = 0; i < NSLOTS; i++) {
		struct slot *s = &pv->slot[i];
		uint32_t n, u, k;
		if (!alive(s, now)) continue;
		n = TAKE(&s->total);
		u = TAKE(&s->user);
		k = TAKE(&s->kernel);
		if (!cur || (int32_t)(s->last_run - latest) > 0) {
			cur = s;
			latest = s->last_run;
		}
		for (b = 0; b < 16; b++) {
			uint32_t av = TAKE(&s->abit[b]), dv = TAKE(&s->dbit[b]);
			if (!n) continue;
			abit[b] += (double)av / n;
			dbit[b] += (double)dv / n;
		}
		if (!n) continue;
		busy += (double)(u + k) / n;
		user += (double)u / n;
	}
	aknob = ctl(V4P_O_AKNOB);
	dknob = ctl(V4P_O_DKNOB);
	if (!closing) {
		double scale = busy > 1 ? 1 / busy : 1;
		double run = busy * scale;
		if (aknob == V4P_AKNOB_USER_I)
			for (b = 0; b < 16; b++) {
				lamp[V4P_ADDRESS + b] = level(abit[b] * scale);
				if (abit[b] * scale >= 0.5) address |= 1u << b;
			}
		if (dknob == V4P_DKNOB_DISPLAY) {
			if (busy > 0) {
				for (b = 0; b < 16; b++) {
					lamp[V4P_DATA + b] = level(dbit[b] / busy);
					if (dbit[b] / busy >= 0.5) data |= 1u << b;
				}
			} else if (cur) {
				data = cur->snap;
				for (b = 0; b < 16; b++)
					lamp[V4P_DATA + b] = data >> b & 1 ? 255 : 0;
			}
		}
		if (aknob < V4P_AKNOB_COUNT) lamp[V4P_AS_USER_I + aknob] = 255;
		if (dknob < V4P_DKNOB_COUNT) lamp[V4P_DS_DATA_PATHS + dknob] = 255;
		lamp[V4P_RUN] = lamp[V4P_MASTER] = level(run);
		lamp[V4P_USER] = level(user * scale);
		lamp[V4P_KERNEL] = level(run - user * scale);
		if (V4P_LOAD(&pv->err_set)) {
			uint32_t err_at = V4P_LOAD(&pv->err_at);
			int32_t age = (int32_t)(now - err_at);
			if (age >= -ERR_MS && age < ERR_MS)
				lamp[V4P_ADRS_ERR] = 255;
		}
	}
	seq = ctl(V4P_O_SEQ);
	if (!cas(v4p_u32(map.base, V4P_O_SEQ), seq, seq | 1)) return;
	V4P_FENCE();
	memcpy(map.base + V4P_O_LAMPS, lamp, sizeof lamp);
	*v4p_u32(map.base, V4P_O_ADDRVAL) = address;
	*v4p_u32(map.base, V4P_O_DATAVAL) = data;
	*v4p_u32(map.base, V4P_O_FLAGS) = !closing;
	*v4p_u32(map.base, V4P_O_FRAME) += 1;
	V4P_STORE(v4p_u32(map.base, V4P_O_SEQ), (seq | 1) + 1);
}

static void tick(void)
{
	uint32_t now = now_ms(), last = V4P_LOAD(&pv->last_pub);

	sample(now);
	if ((int32_t)(now - last) >= FRAME_MS && cas(&pv->last_pub, last, now))
		publish(now, 0);
}

#ifdef _WIN32
static DWORD WINAPI sampler(LPVOID arg)
{
	HANDLE t = CreateWaitableTimerExW(NULL, NULL,
		0x00000002, TIMER_ALL_ACCESS);

	(void)arg;
	while (!stop) {
		LARGE_INTEGER due;

		tick();
		due.QuadPart = panel_mode == PANEL_IDLE ? -100000 : -10000;
		if (t && SetWaitableTimer(t, &due, 0, NULL, NULL, FALSE))
			WaitForSingleObject(t, INFINITE);
		else
			Sleep(1);
	}
	if (t) CloseHandle(t);
	return 0;
}
#else
static void *sampler(void *arg)
{
	(void)arg;
	while (!stop) {
		struct timespec d = { 0, panel_mode == PANEL_IDLE ? 10000000 : 1000000 };

		tick();
		nanosleep(&d, NULL);
	}
	return NULL;
}
#endif

static void shutdown_panel(void)
{
	uint32_t now;
	int i;

	if (!running) return;
	stop = 1;
#ifdef _WIN32
	WaitForSingleObject(thread, 1000);
	CloseHandle(thread);
#else
	pthread_join(thread, NULL);
#endif
	running = 0;
	if (me) V4P_STORE(&me->pid, 0);
	now = now_ms();
	for (i = 0; i < NSLOTS; i++)
		if (alive(&pv->slot[i], now)) return;
	publish(now, 1);
}

void panel_init(void)
{
	const char *path = getenv("V4PANEL");

	if (!path || !*path) return;
	{
#ifdef _WIN32
		char full[1024];

		if (GetFullPathNameA(path, sizeof full, full, NULL)) {
			SetEnvironmentVariableA("V4PANEL", full);
			_putenv_s("V4PANEL", full);
		}
		path = getenv("V4PANEL");
#else
		static char full[8192];

		if (path[0] != '/' && getcwd(full, sizeof full / 2) &&
		    strlen(path) < sizeof full / 2) {
			strcat(strcat(full, "/"), path);
			setenv("V4PANEL", full, 1);
			path = full;
		}
#endif
	}
	if (v4p_map(&map, path)) {
		fprintf(stderr, "v4 panel: cannot open %s\n", path);
		return;
	}
	if (v4p_init(map.base)) {
		fprintf(stderr, "v4 panel: %s has another protocol version\n", path);
		v4p_unmap(&map);
		return;
	}
	pv = (struct priv *)(void *)(map.base + O_PRIV);
}

void panel_start(void)
{
	static int hooked;

	if (!pv || running) return;
	stop = 0;
	me = claim();
#ifdef _WIN32
	thread = CreateThread(NULL, 0, sampler, NULL, 0, NULL);
	running = thread != NULL;
#else
	{
		sigset_t all, old;

		sigfillset(&all);
		pthread_sigmask(SIG_SETMASK, &all, &old);
		running = pthread_create(&thread, NULL, sampler, NULL) == 0;
		pthread_sigmask(SIG_SETMASK, &old, NULL);
	}
#endif
	if (!hooked) {
		hooked = 1;
		atexit(shutdown_panel);
	}
}

void panel_after_fork(void)
{
	running = 0;
	me = NULL;
	panel_start();
}

void panel_block(void)
{
	if (!me || me->pid != my_pid()) return;
	me->snap = display_word();
	mark_run();
}

void panel_addr_error(void)
{
	if (!pv) return;
	V4P_STORE(&pv->err_at, now_ms());
	V4P_STORE(&pv->err_set, 1);
}

uint16_t panel_switches(void)
{
	return pv ? (uint16_t)ctl(V4P_O_SWITCHES) : 0;
}
