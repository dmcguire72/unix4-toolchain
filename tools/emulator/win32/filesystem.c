#include "win.h"

#include <stdlib.h>
#include <string.h>

struct gfile *gfd[V4_NOFILE];

static HANDLE h_conin = INVALID_HANDLE_VALUE;
static HANDLE h_conout = INVALID_HANDLE_VALUE;

int tty_crmod = 1;
static int tty_raw_echo;
static DWORD tty_orig;
static int tty_saved;

static uint8_t con_spill[16];
static int con_nspill;

static HANDLE open_con(const wchar_t *name)
{
	SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };

	return CreateFileW(name, GENERIC_READ | GENERIC_WRITE,
			   FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
			   OPEN_EXISTING, 0, NULL);
}

HANDLE con_in(void)
{
	if (h_conin == INVALID_HANDLE_VALUE) h_conin = open_con(L"CONIN$");
	return h_conin;
}

HANDLE con_out(void)
{
	if (h_conout == INVALID_HANDLE_VALUE) h_conout = open_con(L"CONOUT$");
	return h_conout;
}

struct gfile *gf_new(int kind)
{
	struct gfile *f = calloc(1, sizeof *f);

	if (!f) return NULL;
	f->kind = kind;
	f->h = INVALID_HANDLE_VALUE;
	return f;
}

void gf_unref(struct gfile *f)
{
	if (!f || --f->refs > 0) return;
	if ((f->kind == GF_FILE || f->kind == GF_PIPE) && f->h != INVALID_HANDLE_VALUE)
		CloseHandle(f->h);
	free(f->buf);
	free(f);
}

int gf_install(struct gfile *f)
{
	int i;

	for (i = 0; i < V4_NOFILE; i++) {
		if (!gfd[i]) {
			gfd[i] = f;
			f->refs++;
			return i;
		}
	}
	return -1;
}

static int is_console(HANDLE h)
{
	DWORD m;

	return GetFileType(h) == FILE_TYPE_CHAR && GetConsoleMode(h, &m);
}

void files_init_std(void)
{
	static const DWORD which[3] = { STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
	int i;

	for (i = 0; i < 3; i++) {
		HANDLE h = GetStdHandle(which[i]), d;
		struct gfile *f;

		if (h == NULL || h == INVALID_HANDLE_VALUE) continue;
		if (is_console(h)) {
			f = gf_new(GF_CON);
		} else {
			if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(),
					     &d, 0, TRUE, DUPLICATE_SAME_ACCESS))
				continue;
			f = gf_new(GetFileType(d) == FILE_TYPE_PIPE ? GF_PIPE : GF_FILE);
			if (f) f->h = d;
		}
		if (!f) continue;
		f->rd = 1;
		f->wr = 1;
		gfd[i] = f;
		f->refs = 1;
	}
}

HANDLE gf_host_handle(struct gfile *f, int for_write)
{
	if (!f) return NULL;
	switch (f->kind) {
	case GF_FILE: case GF_PIPE: return f->h;
	case GF_CON: return for_write ? con_out() : con_in();
	default: return NULL;
	}
}

static int put_utf8(uint32_t c, uint8_t *dst, int room, int *o)
{
	uint8_t t[4];
	int n, k;

	if (c >= 0xF000 && c <= 0xF0FF) { t[0] = (uint8_t)c; n = 1; }
	else if (c < 0x80) { t[0] = (uint8_t)c; n = 1; }
	else if (c < 0x800) { t[0] = 0xC0 | c >> 6; t[1] = 0x80 | (c & 63); n = 2; }
	else if (c < 0x10000) { t[0] = 0xE0 | c >> 12; t[1] = 0x80 | (c >> 6 & 63); t[2] = 0x80 | (c & 63); n = 3; }
	else { t[0] = 0xF0 | c >> 18; t[1] = 0x80 | (c >> 12 & 63); t[2] = 0x80 | (c >> 6 & 63); t[3] = 0x80 | (c & 63); n = 4; }
	for (k = 0; k < n; k++) {
		if (*o < room) dst[(*o)++] = t[k];
		else if (con_nspill < (int)sizeof con_spill) con_spill[con_nspill++] = t[k];
	}
	return n;
}

static void con_drain_line(HANDLE in)
{
	wchar_t w;
	DWORD got;

	while (ReadConsoleW(in, &w, 1, &got, NULL) && got == 1 && w != L'\n')
		;
}

static int con_read(uint8_t *dst, uint32_t n)
{
	HANDLE in = con_in();
	DWORD mode = 0;
	int o = 0;

	if (con_nspill) {
		int k = con_nspill < (int)n ? con_nspill : (int)n;

		memcpy(dst, con_spill, k);
		memmove(con_spill, con_spill + k, con_nspill - k);
		con_nspill -= k;
		return k;
	}
	if (in == INVALID_HANDLE_VALUE) return 0;
	GetConsoleMode(in, &mode);

	for (;;) {
		wchar_t w[256];
		DWORD want = n < 256 ? n : 256, got = 0, i;
		int cooked = (mode & ENABLE_LINE_INPUT) != 0;
		int eof = 0, stop = 0;
		static wchar_t hi_sur;

		if (sig_interrupted()) return -4;
		if (!ReadConsoleW(in, w, want, &got, NULL)) {
			if (GetLastError() == ERROR_OPERATION_ABORTED) {
				if (sig_interrupted()) return -4;
				continue;
			}
			return -V4_EIO;
		}
		if (got == 0) {
			if (sig_interrupted()) return -4;
			continue;
		}
		for (i = 0; i < got && !stop; i++) {
			uint32_t c = w[i];

			if (c >= 0xD800 && c < 0xDC00) { hi_sur = (wchar_t)c; continue; }
			if (c >= 0xDC00 && c <= 0xDFFF) {
				c = hi_sur ? 0x10000 + ((hi_sur - 0xD800) << 10) + (c - 0xDC00) : '?';
				hi_sur = 0;
			}
			if (c == '\r') {
				if (cooked) continue;
				if (tty_crmod) c = '\n';
			} else if (cooked && (c == 0x1A || c == 0x04)) {
				int j, nl = 0;

				for (j = (int)i + 1; j < (int)got; j++) if (w[j] == L'\n') nl = 1;
				if (!nl) con_drain_line(in);
				eof = o == 0;
				stop = 1;
				break;
			}
			put_utf8(c, dst, (int)n, &o);
			if (tty_raw_echo && !cooked) {
				DWORD wr;
				char e = (char)(c == '\n' ? '\n' : c);

				if (c < 0x80) WriteFile(con_out(), &e, 1, &wr, NULL);
			}
		}
		if (eof) return 0;
		if (o > 0) return o;
	}
}

uint16_t tty_get(void)
{
	DWORD m;
	uint16_t f = 0;

	if (!GetConsoleMode(con_in(), &m)) return 010 | 020;
	if ((m & ENABLE_ECHO_INPUT) || tty_raw_echo) f |= 010;
	if (tty_crmod) f |= 020;
	if (!(m & ENABLE_LINE_INPUT)) f |= 040;
	return f;
}

void tty_set(uint16_t f)
{
	HANDLE in = con_in();
	DWORD m;

	if (!GetConsoleMode(in, &m)) return;
	if (f & 040) {
		m &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT);
		tty_raw_echo = (f & 010) != 0;
	} else {
		m |= ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT;
		if (f & 010) m |= ENABLE_ECHO_INPUT;
		else m &= ~ENABLE_ECHO_INPUT;
		tty_raw_echo = 0;
	}
	tty_crmod = (f & 020) != 0;
	SetConsoleMode(in, m);
}

void tty_save(void)
{
	tty_saved = GetConsoleMode(con_in(), &tty_orig) != 0;
}

void tty_restore(void)
{
	if (!is_child && tty_saved) SetConsoleMode(con_in(), tty_orig);
}

int gf_read(struct gfile *f, uint8_t *dst, uint32_t n)
{
	DWORD got = 0;

	if (n == 0) return 0;
	switch (f->kind) {
	case GF_MEM: {
		uint32_t k = f->pos < f->len ? f->len - f->pos : 0;

		if (k > n) k = n;
		memcpy(dst, f->buf + f->pos, k);
		f->pos += k;
		return (int)k;
	}
	case GF_CON:
		return con_read(dst, n);
	default:
		if (!f->rd) return -V4_EBADF;
		if (sig_interrupted()) return -4;
		if (!ReadFile(f->h, dst, n, &got, NULL)) {
			DWORD e = GetLastError();

			if (e == ERROR_BROKEN_PIPE || e == ERROR_HANDLE_EOF) return 0;
			if (e == ERROR_OPERATION_ABORTED) return -4;
			return -win_errno(e);
		}
		return (int)got;
	}
}

int gf_write(struct gfile *f, const uint8_t *src, uint32_t n)
{
	HANDLE h;
	uint32_t done = 0;

	switch (f->kind) {
	case GF_MEM:
		return -V4_EBADF;
	case GF_CON:
		h = con_out();
		break;
	default:
		if (!f->wr) return -V4_EBADF;
		h = f->h;
	}
	while (done < n) {
		DWORD w = 0;

		if (!WriteFile(h, src + done, n - done, &w, NULL)) {
			DWORD e = GetLastError();

			if (e == ERROR_NO_DATA || e == ERROR_BROKEN_PIPE) return -1000;	/* EPIPE */
			if (e == ERROR_OPERATION_ABORTED) return done ? (int)done : -4;
			return done ? (int)done : -win_errno(e);
		}
		done += w;
		if (w == 0) break;
	}
	return (int)done;
}
