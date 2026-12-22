#include "win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

wchar_t g_root[HPATH_MAX];
char    g_cwd[GPATH_MAX] = "/";

#define HOSTROOT_INO 0177776
#define HOSTROOT_DEV 0
#define DRIVE_INO(c) ((uint16_t)(0177000 | ((c) - 'a')))

int utf8_to_w(const char *s, wchar_t *out, size_t outn)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, out, (int)outn);

	if (n <= 0) { if (outn) out[0] = 0; return -1; }
	return n - 1;
}

int w_to_utf8(const wchar_t *w, char *out, size_t outn)
{
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)outn, NULL, NULL);

	if (n <= 0) { if (outn) out[0] = 0; return -1; }
	return n - 1;
}

static int reserved_byte(unsigned c)
{
	return c < 32 || c == '"' || c == '*' || c == ':' || c == '<' ||
	       c == '>' || c == '?' || c == '\\' || c == '|';
}

int gname_to_w(const char *s, size_t n, wchar_t *out, size_t outn)
{
	size_t i = 0, o = 0;

	while (i < n) {
		unsigned c = (uint8_t)s[i];
		uint32_t cp = 0xF000 + c;
		size_t len = 1;

		if (c < 0x80) {
			if (!reserved_byte(c)) cp = c;
		} else {
			size_t need = c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
			uint32_t v = need == 4 ? c & 7 : need == 3 ? c & 15 : c & 31;
			size_t k;

			if (need && i + need <= n) {
				for (k = 1; k < need; k++) {
					unsigned d = (uint8_t)s[i + k];
					if ((d & 0xC0) != 0x80) break;
					v = v << 6 | (d & 0x3F);
				}
				if (k == need && !(need == 3 && v < 0x800) &&
				    !(need == 4 && (v < 0x10000 || v > 0x10FFFF)) &&
				    !(v >= 0xD800 && v <= 0xDFFF)) {
					cp = v;
					len = need;
				}
			}
		}
		if (o + 3 > outn) return -1;
		if (cp >= 0x10000) {
			cp -= 0x10000;
			out[o++] = (wchar_t)(0xD800 + (cp >> 10));
			out[o++] = (wchar_t)(0xDC00 + (cp & 0x3FF));
		} else {
			out[o++] = (wchar_t)cp;
		}
		i += len;
	}
	out[o] = 0;
	return (int)o;
}

int wname_to_g(const wchar_t *w, size_t n, char *out, size_t outn)
{
	size_t i, o = 0;

	for (i = 0; i < n; i++) {
		uint32_t c = w[i];
		uint8_t tmp[4];
		size_t k, len;

		if (c >= 0xF000 && c <= 0xF0FF) {
			tmp[0] = (uint8_t)c;
			len = 1;
		} else {
			if (c >= 0xD800 && c < 0xDC00 && i + 1 < n &&
			    w[i + 1] >= 0xDC00 && w[i + 1] <= 0xDFFF) {
				c = 0x10000 + ((c - 0xD800) << 10) + (w[i + 1] - 0xDC00);
				i++;
			} else if (c >= 0xD800 && c <= 0xDFFF) {
				c = '?';
			}
			if (c < 0x80) { tmp[0] = (uint8_t)c; len = 1; }
			else if (c < 0x800) { tmp[0] = 0xC0 | c >> 6; tmp[1] = 0x80 | (c & 63); len = 2; }
			else if (c < 0x10000) { tmp[0] = 0xE0 | c >> 12; tmp[1] = 0x80 | (c >> 6 & 63); tmp[2] = 0x80 | (c & 63); len = 3; }
			else { tmp[0] = 0xF0 | c >> 18; tmp[1] = 0x80 | (c >> 12 & 63); tmp[2] = 0x80 | (c >> 6 & 63); tmp[3] = 0x80 | (c & 63); len = 4; }
		}
		if (o + len + 1 > outn) return -1;
		for (k = 0; k < len; k++) out[o++] = (char)tmp[k];
	}
	out[o] = 0;
	return (int)o;
}

void v4_alias(const char *name, char out[15])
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

static int looks_like_alias(const char *c, size_t l)
{
	const char *t = memchr(c, '~', l);
	size_t i;

	if (l > 14 || !t || (size_t)(t - c) + 7 > l) return 0;
	for (i = 0; i < 6; i++)
		if (!isxdigit((unsigned char)t[1 + i])) return 0;
	return 1;
}

struct unalias_ctx {
	const char *want;
	wchar_t found[HPATH_MAX];
	int ok;
};

static int unalias_cb(const wchar_t *name, size_t nlen, uint64_t id, DWORD attr, void *vp)
{
	struct unalias_ctx *u = vp;
	char g[1024], al[15];

	(void)id; (void)attr;
	if (wname_to_g(name, nlen, g, sizeof g) < 0 || strlen(g) <= 14) return 0;
	v4_alias(g, al);
	if (strcmp(al, u->want) != 0) return 0;
	if (nlen >= HPATH_MAX) return 0;
	memcpy(u->found, name, nlen * sizeof(wchar_t));
	u->found[nlen] = 0;
	u->ok = 1;
	return 1;
}

void guest_str(uint16_t a, char *out, size_t n)
{
	size_t i = 0;

	while (i + 1 < n && mem[(uint16_t)(a + i)]) {
		out[i] = (char)mem[(uint16_t)(a + i)];
		i++;
	}
	out[i] = 0;
}

int empty_is_cwd;

static int check_dir(const char **comp, const size_t *clen, int n)
{
	static wchar_t h[HPATH_MAX];
	char g[GPATH_MAX];
	size_t o = 0;
	DWORD a;
	int i, k;

	for (i = 0; i < n; i++) {
		if (o + clen[i] + 2 > GPATH_MAX) return -1;
		g[o++] = '/';
		memcpy(g + o, comp[i], clen[i]);
		o += clen[i];
	}
	g[o] = 0;
	k = gpath_map(g, h);
	if (k < 0) return -1;
	if (k != HK_REAL) return 0;
	a = GetFileAttributesW(h);
	if (a == INVALID_FILE_ATTRIBUTES) return -1;
	return (a & FILE_ATTRIBUTE_DIRECTORY) ? 0 : -2;
}

int gpath_abs(const char *in, char *out)
{
	char buf[GPATH_MAX * 2];
	const char *comp[512];
	size_t clen[512];
	int top = 0, ncwd, i;
	const char *p;
	size_t o = 0;

	if (!in[0]) return -1;
	if (in[0] == '/') snprintf(buf, sizeof buf, "%s", in);
	else snprintf(buf, sizeof buf, "%s/%s", g_cwd, in);

	ncwd = 0;
	if (in[0] != '/')
		for (p = g_cwd; *p; p++)
			if (*p != '/' && (p == g_cwd || p[-1] == '/')) ncwd++;

	for (p = buf; *p; ) {
		size_t l;

		while (*p == '/') p++;
		if (!*p) break;
		l = strcspn(p, "/");

		if (((l == 1 && p[0] == '.') || (l == 2 && !memcmp(p, "..", 2))) &&
		    top > ncwd && (i = check_dir(comp, clen, top)) != 0)
			return i;
		if (l == 1 && p[0] == '.') {
		} else if (l == 2 && p[0] == '.' && p[1] == '.') {
			if (top > 0) top--;
			if (ncwd > top) ncwd = top;
		} else {
			if (top >= 512) return -1;
			comp[top] = p;
			clen[top] = l;
			top++;
		}
		p += l;
	}
	if (top == 0) {
		strcpy(out, "/");
		return 0;
	}
	for (i = 0; i < top; i++) {
		if (o + clen[i] + 2 > GPATH_MAX) return -1;
		out[o++] = '/';
		memcpy(out + o, comp[i], clen[i]);
		o += clen[i];
	}
	out[o] = 0;
	return 0;
}

static int starts_comp(const char *p, const char *pre)
{
	size_t n = strlen(pre);

	return strncmp(p, pre, n) == 0 && (p[n] == 0 || p[n] == '/');
}

static int wappend(wchar_t *out, size_t *o, const wchar_t *s)
{
	size_t n = wcslen(s);

	if (*o + n + 1 > HPATH_MAX) return -1;
	memcpy(out + *o, s, n * sizeof(wchar_t));
	*o += n;
	out[*o] = 0;
	return 0;
}

static int append_comp(wchar_t *out, size_t *o, const char *c, size_t l)
{
	wchar_t w[1024];

	if (gname_to_w(c, l, w, 1024) < 0) return -1;
	if (wappend(out, o, L"\\") < 0) return -1;
	return wappend(out, o, w);
}

static int is_link(const wchar_t *p)
{
	WIN32_FIND_DATAW fd;
	DWORD a = GetFileAttributesW(p);
	HANDLE f;

	if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_REPARSE_POINT))
		return 0;
	f = FindFirstFileW(p, &fd);
	if (f == INVALID_HANDLE_VALUE) return 1;
	FindClose(f);
	return IsReparseTagNameSurrogate(fd.dwReserved0) != 0;
}

int gpath_map(const char *g, wchar_t *out)
{
	const char *rest = g;
	size_t o = 0;

	out[0] = 0;
	if (!strcmp(g, "/dev/null")) { wcscpy(out, L"\\\\.\\NUL"); return HK_NULLDEV; }
	if (!strcmp(g, "/dev/console") || !strncmp(g, "/dev/tty", 8)) {
		if (!strchr(g + 5, '/')) return HK_TTYDEV;
	}
	if (host_enabled && !strcmp(g, "/host")) return HK_HOSTROOT;

	if (host_enabled && starts_comp(g, "/host")) {
		const char *c = g + 6;
		size_t l = strcspn(c, "/");

		if (l == 1 && isalpha((unsigned char)c[0])) {
			wchar_t d[8];

			swprintf(d, 8, L"\\\\?\\%c:", toupper((unsigned char)c[0]));
			wappend(out, &o, d);
			rest = c + 1;
		} else if (l == 3 && !strncmp(c, "unc", 3)) {
			const char *srv = c + 4, *shr;
			size_t ls, lh;

			if (c[3] != '/') return -V4_ENOENT;
			ls = strcspn(srv, "/");
			if (!ls || srv[ls] != '/') return -V4_ENOENT;
			shr = srv + ls + 1;
			lh = strcspn(shr, "/");
			if (!lh) return -V4_ENOENT;
			wappend(out, &o, L"\\\\?\\UNC");
			if (append_comp(out, &o, srv, ls) < 0 ||
			    append_comp(out, &o, shr, lh) < 0)
				return -V4_ENOENT;
			rest = shr + lh;
		} else {
			return -V4_ENOENT;
		}
	} else {
		if (wappend(out, &o, g_root) < 0) return -V4_ENOENT;
	}

	while (*rest) {
		size_t l, nl, save;

		while (*rest == '/') rest++;
		if (!*rest) break;
		l = strcspn(rest, "/");
		save = o;
		if (append_comp(out, &o, rest, l) < 0) return -V4_ENOENT;

		nl = l;
		if (l > 14 && !host_enabled &&
		    GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) {
			nl = 14;
			o = save;
			if (append_comp(out, &o, rest, nl) < 0) return -V4_ENOENT;
		}
		if (looks_like_alias(rest, nl) && save > 0 &&
		    GetFileAttributesW(out) == INVALID_FILE_ATTRIBUTES) {
			struct unalias_ctx *u = malloc(sizeof *u);
			wchar_t *parent = malloc(HPATH_MAX * sizeof(wchar_t));
			char want[16];

			if (u && parent) {
				memcpy(want, rest, nl);
				want[nl] = 0;
				u->want = want;
				u->ok = 0;
				memcpy(parent, out, save * sizeof(wchar_t));
				parent[save] = 0;
				if (parent[save - 1] == L':') wcscat(parent, L"\\");
				dir_enum(parent, unalias_cb, u);
				if (u->ok) {
					o = save;
					out[o] = 0;
					wappend(out, &o, L"\\");
					wappend(out, &o, u->found);
				}
			}
			free(u);
			free(parent);
		}
		if (!host_enabled && is_link(out)) return -V4_EACCES;
		rest += l;
	}
	if (o && out[o - 1] == L':') wappend(out, &o, L"\\");
	return HK_REAL;
}

int guest_path(uint16_t a, char *gabs, wchar_t *host)
{
	char raw[GPATH_MAX];

	int r;

	guest_str(a, raw, sizeof raw);
	if (!raw[0] && empty_is_cwd) strcpy(raw, ".");
	r = gpath_abs(raw, gabs);
	if (r < 0) return r == -2 ? -V4_ENOTDIR : -V4_ENOENT;
	return gpath_map(gabs, host);
}

const wchar_t *strip_verbatim(const wchar_t *p, wchar_t *buf, size_t n)
{
	if (!wcsncmp(p, L"\\\\?\\UNC\\", 8)) {
		size_t l = wcslen(p + 8);

		if (l + 3 > n || l + 2 >= MAX_PATH) return p;
		buf[0] = L'\\';
		buf[1] = L'\\';
		wcscpy(buf + 2, p + 8);
		return buf;
	}
	if (!wcsncmp(p, L"\\\\?\\", 4) && wcslen(p + 4) < MAX_PATH)
		return p + 4;
	return p;
}

static int full_verbatim(const wchar_t *in, wchar_t *out)
{
	wchar_t full[HPATH_MAX];
	DWORD n;

	if (!wcsncmp(in, L"\\\\?\\", 4)) {
		if (wcslen(in) >= HPATH_MAX) return -1;
		wcscpy(out, in);
		return 0;
	}
	n = GetFullPathNameW(in, HPATH_MAX, full, NULL);
	if (!n || n >= HPATH_MAX - 8) return -1;
	if (full[0] == L'\\' && full[1] == L'\\')
		swprintf(out, HPATH_MAX, L"\\\\?\\UNC\\%ls", full + 2);
	else
		swprintf(out, HPATH_MAX, L"\\\\?\\%ls", full);
	return 0;
}

int set_root(const wchar_t *dir)
{
	wchar_t v[HPATH_MAX];
	DWORD a;
	size_t n;

	if (full_verbatim(dir, v) < 0) return -1;
	a = GetFileAttributesW(v);
	if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) return -1;
	n = wcslen(v);
	while (n > 4 && v[n - 1] == L'\\') v[--n] = 0;
	wcscpy(g_root, v);
	return 0;
}

int gpath_from_host(const wchar_t *h, char *out, size_t n)
{
	wchar_t v[HPATH_MAX];
	const wchar_t *rel;
	size_t rl = wcslen(g_root), o;
	char *p;

	if (full_verbatim(h, v) < 0) return -1;
	if (!_wcsnicmp(v, g_root, rl) && (v[rl] == 0 || v[rl] == L'\\')) {
		rel = v + rl;
		o = snprintf(out, n, "%s", "");
	} else if (!host_enabled) {
		return -1;
	} else if (iswalpha(v[4]) && v[5] == L':') {
		o = snprintf(out, n, "/host/%c", towlower(v[4]));
		rel = v + 6;
	} else if (!wcsncmp(v, L"\\\\?\\UNC\\", 8)) {
		o = snprintf(out, n, "/host/unc");
		rel = v + 7;
	} else {
		return -1;
	}
	while (*rel) {
		size_t l;

		while (*rel == L'\\') rel++;
		if (!*rel) break;
		l = wcscspn(rel, L"\\");
		if (o + 2 >= n) return -1;
		out[o++] = '/';
		if (wname_to_g(rel, l, out + o, n - o) < 0) return -1;
		o += strlen(out + o);
		rel += l;
	}
	if (o == 0) snprintf(out, n, "/");
	for (p = out; *p; p++) if (*p == '\\') *p = '/';
	return 0;
}

int dir_enum(const wchar_t *hdir, dir_cb cb, void *ctx)
{
	HANDLE d;
	BYTE *buf;
	int first = 1;
	const DWORD bsz = 64 * 1024;

	d = CreateFileW(hdir, FILE_LIST_DIRECTORY,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if (d == INVALID_HANDLE_VALUE) return -win_errno(GetLastError());
	buf = malloc(bsz);
	if (!buf) { CloseHandle(d); return -V4_ENOMEM; }

	for (;;) {
		FILE_ID_BOTH_DIR_INFO *e;
		BOOL ok = GetFileInformationByHandleEx(d,
				first ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo,
				buf, bsz);

		if (!ok) {
			DWORD err = GetLastError();

			if (err == ERROR_NO_MORE_FILES) break;
			if (first) goto fallback;
			break;
		}
		first = 0;
		for (e = (FILE_ID_BOTH_DIR_INFO *)buf; ;
		     e = (FILE_ID_BOTH_DIR_INFO *)((BYTE *)e + e->NextEntryOffset)) {
			if (cb(e->FileName, e->FileNameLength / sizeof(WCHAR),
			       (uint64_t)e->FileId.QuadPart, e->FileAttributes, ctx))
				goto done;
			if (!e->NextEntryOffset) break;
		}
	}
done:
	free(buf);
	CloseHandle(d);
	return 0;

fallback:
	free(buf);
	CloseHandle(d);
	{
		wchar_t pat[HPATH_MAX];
		WIN32_FIND_DATAW fd;
		HANDLE f;
		size_t n = wcslen(hdir);

		if (n + 3 > HPATH_MAX) return -V4_ENOENT;
		wcscpy(pat, hdir);
		if (pat[n - 1] != L'\\') wcscat(pat, L"\\");
		wcscat(pat, L"*");
		f = FindFirstFileExW(pat, FindExInfoBasic, &fd, FindExSearchNameMatch, NULL, 0);
		if (f == INVALID_HANDLE_VALUE) return -win_errno(GetLastError());
		do {
			if (cb(fd.cFileName, wcslen(fd.cFileName), 0, fd.dwFileAttributes, ctx))
				break;
		} while (FindNextFileW(f, &fd));
		FindClose(f);
	}
	return 0;
}

uint16_t fold16(uint64_t v)
{
	uint16_t r = (uint16_t)(v ^ (v >> 16) ^ (v >> 32) ^ (v >> 48));

	return r ? r : 1;
}

static uint16_t name_ino(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; }
	return fold16(h);
}

static void parent_of(const char *g, char *out)
{
	char *s;

	strcpy(out, g);
	s = strrchr(out, '/');
	if (!s || s == out) strcpy(out, "/");
	else *s = 0;
}

struct snap {
	uint8_t *buf;
	uint32_t len, cap;
	int is_root, saw_host;
	uint32_t count;
};

static int snap_add(struct snap *s, uint16_t ino, const char *name)
{
	char al[15];

	if (s->len + 16 > s->cap) {
		uint32_t nc = s->cap ? s->cap * 2 : 1024;
		uint8_t *nb = realloc(s->buf, nc);

		if (!nb) return -1;
		s->buf = nb;
		s->cap = nc;
	}
	memset(s->buf + s->len, 0, 16);
	s->buf[s->len] = (uint8_t)ino;
	s->buf[s->len + 1] = (uint8_t)(ino >> 8);
	v4_alias(name, al);
	memcpy(s->buf + s->len + 2, al, strlen(al));
	s->len += 16;
	return 0;
}

static int is_dots(const wchar_t *n, size_t l)
{
	return (l == 1 && n[0] == L'.') || (l == 2 && n[0] == L'.' && n[1] == L'.');
}

static int snap_cb(const wchar_t *name, size_t nlen, uint64_t id, DWORD attr, void *vp)
{
	struct snap *s = vp;
	char g[1024];

	(void)attr;
	if (is_dots(name, nlen)) return 0;
	if (wname_to_g(name, nlen, g, sizeof g) < 0) return 0;
	if (s->is_root && !strcmp(g, "host")) {
		s->saw_host = 1;
		return 0;
	}
	if (s->buf) snap_add(s, id ? fold16(id) : name_ino(g), g);
	s->count++;
	return 0;
}

static int vstat_path_ex(const char *g, struct vstat *st, int want_size);

int dir_snapshot(const char *g, uint8_t **out, uint32_t *outlen)
{
	struct snap s = {0};
	struct vstat dot, dotdot;
	char par[GPATH_MAX];
	wchar_t h[HPATH_MAX];
	int k = gpath_map(g, h), r;

	if (k < 0) return -k;
	if (k != HK_REAL && k != HK_HOSTROOT) return V4_ENOTDIR;
	parent_of(g, par);
	if ((r = vstat_path_ex(g, &dot, 0)) != 0) return r;
	if ((r = vstat_path_ex(par, &dotdot, 0)) != 0) return r;
	if (!(dot.mode & 040000)) return V4_ENOTDIR;

	s.cap = 1024;
	s.buf = malloc(s.cap);
	if (!s.buf) return V4_ENOMEM;
	snap_add(&s, dot.ino, ".");
	snap_add(&s, dotdot.ino, "..");

	if (k == HK_HOSTROOT) {
		DWORD drives = GetLogicalDrives();
		int i;

		for (i = 0; i < 26; i++) {
			char nm[2] = { (char)('a' + i), 0 };

			if (drives & (1u << i)) snap_add(&s, DRIVE_INO('a' + i), nm);
		}
	} else {
		s.is_root = host_enabled && !strcmp(g, "/");
		r = dir_enum(h, snap_cb, &s);
		if (r < 0) { free(s.buf); return -r; }
		if (s.is_root) snap_add(&s, HOSTROOT_INO, "host");
	}
	*out = s.buf;
	*outlen = s.len;
	return 0;
}

static uint32_t dir_bytes(const char *g, const wchar_t *h)
{
	struct snap s = {0};

	s.is_root = host_enabled && !strcmp(g, "/");
	if (dir_enum(h, snap_cb, &s) < 0) return 32;
	return (s.count + 2 + (s.is_root ? 1 : 0)) * 16;
}

int64_t filetime_to_unix(const FILETIME *ft)
{
	uint64_t v = (uint64_t)ft->dwHighDateTime << 32 | ft->dwLowDateTime;

	if (v < 116444736000000000ULL) return 0;
	return (int64_t)((v - 116444736000000000ULL) / 10000000ULL);
}

static void finish_mode(struct vstat *st, uint16_t type, uint16_t perm)
{
	st->mode = 0100000 | type | perm;
	if (!type && st->size > 4096) st->mode |= 010000;
}

int vstat_handle(HANDLE h, struct vstat *st)
{
	BY_HANDLE_FILE_INFORMATION bi;
	DWORD t = GetFileType(h);

	memset(st, 0, sizeof *st);
	st->uid = g_ruid;
	st->gid = g_rgid;
	st->nlink = 1;
	if (t == FILE_TYPE_CHAR || t == FILE_TYPE_PIPE) {
		time_t now = time(NULL);

		st->atime = st->mtime = now;
		if (t == FILE_TYPE_CHAR) {
			st->rdev = 0x0100;
			finish_mode(st, 020000, 0666);
		} else {
			finish_mode(st, 0, 0600);
		}
		return 0;
	}
	if (!GetFileInformationByHandle(h, &bi)) return win_errno(GetLastError());
	st->dev = fold16(bi.dwVolumeSerialNumber);
	st->ino = fold16((uint64_t)bi.nFileIndexHigh << 32 | bi.nFileIndexLow);
	st->nlink = bi.nNumberOfLinks > 255 ? 255 : (uint8_t)bi.nNumberOfLinks;
	st->size = bi.nFileSizeHigh ? 0xFFFFFFu : bi.nFileSizeLow;
	st->atime = filetime_to_unix(&bi.ftLastAccessTime);
	st->mtime = filetime_to_unix(&bi.ftLastWriteTime);
	if (bi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		if (st->nlink < 2) st->nlink = 2;
		finish_mode(st, 040000, 0755);
	} else {
		finish_mode(st, 0, (bi.dwFileAttributes & FILE_ATTRIBUTE_READONLY) ? 0444 : 0644);
	}
	return 0;
}

static int has_exe_ext(const wchar_t *p)
{
	const wchar_t *d = wcsrchr(p, L'.');

	return d && !wcschr(d, L'\\') &&
	       (!_wcsicmp(d, L".exe") || !_wcsicmp(d, L".com") ||
		!_wcsicmp(d, L".bat") || !_wcsicmp(d, L".cmd"));
}

static int vstat_path_ex(const char *g, struct vstat *st, int want_size)
{
	wchar_t h[HPATH_MAX];
	int k = gpath_map(g, h), r;
	HANDLE f;
	int readable = 1;

	if (k < 0) return -k;
	memset(st, 0, sizeof *st);
	st->uid = g_ruid;
	st->gid = g_rgid;
	if (k == HK_HOSTROOT) {
		DWORD drives = GetLogicalDrives(), n = 0;
		int i;

		for (i = 0; i < 26; i++) if (drives & (1u << i)) n++;
		st->dev = HOSTROOT_DEV;
		st->ino = HOSTROOT_INO;
		st->nlink = 2;
		st->size = (n + 2) * 16;
		st->atime = st->mtime = time(NULL);
		finish_mode(st, 040000, 0555);
		return 0;
	}
	if (k == HK_NULLDEV || k == HK_TTYDEV) {
		st->nlink = 1;
		st->rdev = k == HK_NULLDEV ? 0x0102 : 0x0100;
		st->ino = k == HK_NULLDEV ? 0177701 : 0177702;
		st->atime = st->mtime = time(NULL);
		finish_mode(st, 020000, 0666);
		return 0;
	}

	f = CreateFileW(h, GENERIC_READ,
			FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		readable = 0;
		f = CreateFileW(h, FILE_READ_ATTRIBUTES,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
				NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
	}
	if (f == INVALID_HANDLE_VALUE) return win_errno(GetLastError());
	r = vstat_handle(f, st);
	if (r == 0 && !(st->mode & 040000)) {
		uint8_t m[2];
		DWORD got = 0;

		if (has_exe_ext(h))
			st->mode |= 0111;
		else if (readable && st->size >= 16 && ReadFile(f, m, 2, &got, NULL) && got == 2) {
			uint16_t magic = m[0] | m[1] << 8;

			if (magic == V4_AOUT_OMAGIC || magic == V4_AOUT_NMAGIC)
				st->mode |= 0111;
		}
	}
	CloseHandle(f);
	if (r) return r;

	if (st->mode & 040000) {
		if (!strncmp(g, "/host/", 6) && g[7] == 0)
			st->ino = DRIVE_INO(tolower((unsigned char)g[6]));
		if (want_size) st->size = dir_bytes(g, h);
	}
	return 0;
}

int vstat_path(const char *g, struct vstat *st)
{
	return vstat_path_ex(g, st, 1);
}
