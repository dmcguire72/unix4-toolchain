enum { E_OK = 0, E_FAIL = 1, E_CANCEL = 2 };

static char g_err[2048];
static volatile sig_atomic_t g_cancel;

static int fail(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_err, sizeof g_err, fmt, ap);
    va_end(ap);
    return E_FAIL;
}

#define TRY(x) do { int rc_ = (x); if (rc_) return rc_; } while (0)

static int tick(void) { return g_cancel ? E_CANCEL : E_OK; }

static void on_sigint(int sig) { (void)sig; g_cancel = 1; }

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) { fputs("v4linux-setup: out of memory\n", stderr); exit(1); }
    return p;
}

static void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) { fputs("v4linux-setup: out of memory\n", stderr); exit(1); }
    return p;
}

static char *xstrdup(const char *s) { return strcpy(xmalloc(strlen(s) + 1), s); }

static char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static char *xasprintf(const char *fmt, ...) {
    va_list ap;
    char *out;
    va_start(ap, fmt);
    if (vasprintf(&out, fmt, ap) < 0) { fputs("v4linux-setup: out of memory\n", stderr); exit(1); }
    va_end(ap);
    return out;
}

static double now_mono(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void sleep_ms(int ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

typedef struct { char **v; size_t n, cap; } SL;

static void sl_push(SL *l, char *s) {
    if (l->n == l->cap) { l->cap = l->cap ? l->cap * 2 : 16; l->v = xrealloc(l->v, l->cap * sizeof *l->v); }
    l->v[l->n++] = s;
}

static void sl_free(SL *l) {
    for (size_t i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    memset(l, 0, sizeof *l);
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

typedef struct { char *d; size_t n, cap; } Buf;

static void buf_add(Buf *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        b->d = xrealloc(b->d, b->cap);
    }
    memcpy(b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = 0;
}

static const char *buf_str(Buf *b) { if (!b->d) buf_add(b, "", 0); return b->d; }

static bool starts_with(const char *s, const char *p) { return strncmp(s, p, strlen(p)) == 0; }

static bool lexists(const char *p) { struct stat st; return lstat(p, &st) == 0; }
static bool exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static bool isdir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static bool isfile(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }
static bool islink(const char *p) { struct stat st; return lstat(p, &st) == 0 && S_ISLNK(st.st_mode); }
static bool islnk_dir(const char *p) { struct stat st; return lstat(p, &st) == 0 && S_ISDIR(st.st_mode); }

static char *path_join(const char *a, const char *b) {
    if (b[0] == '/' || !a[0]) return xstrdup(b);
    size_t n = strlen(a);
    return xasprintf("%s%s%s", a, (n && a[n - 1] == '/') ? "" : "/", b);
}

static char *path_dirname(const char *p) {
    const char *slash = strrchr(p, '/');
    if (!slash) return xstrdup("");
    size_t n = (size_t)(slash - p) + 1;
    char *out = xmalloc(n + 1);
    memcpy(out, p, n);
    out[n] = 0;
    size_t k = n;
    while (k > 1 && out[k - 1] == '/') out[--k] = 0;
    return out;
}

static const char *path_basename(const char *p) {
    const char *slash = strrchr(p, '/');
    return slash ? slash + 1 : p;
}

static char *path_normpath(const char *path) {
    if (!path[0]) return xstrdup(".");
    bool abs_ = path[0] == '/';
    int lead = abs_ ? ((path[1] == '/' && path[2] != '/') ? 2 : 1) : 0;
    SL out = {0};
    char *copy = xstrdup(path), *save = NULL;
    for (char *tok = strtok_r(copy, "/", &save); tok; tok = strtok_r(NULL, "/", &save)) {
        if (!*tok || !strcmp(tok, ".")) continue;
        if (strcmp(tok, "..") ||
            (!abs_ && out.n == 0) || (out.n && !strcmp(out.v[out.n - 1], ".."))) {
            sl_push(&out, xstrdup(tok));
        } else if (out.n) {
            free(out.v[--out.n]);
        }
    }
    Buf b = {0};
    for (int i = 0; i < lead; i++) buf_add(&b, "/", 1);
    for (size_t i = 0; i < out.n; i++) {
        if (i) buf_add(&b, "/", 1);
        buf_add(&b, out.v[i], strlen(out.v[i]));
    }
    char *res = xstrdup(b.n ? buf_str(&b) : ".");
    free(b.d);
    sl_free(&out);
    free(copy);
    return res;
}

static char *path_abspath(const char *p) {
    if (p[0] == '/') return path_normpath(p);
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof cwd)) strcpy(cwd, "/");
    char *joined = path_join(cwd, p), *res = path_normpath(joined);
    free(joined);
    return res;
}

static char *path_realpath(const char *p) {
    char buf[PATH_MAX];
    if (realpath(p, buf)) return xstrdup(buf);
    char *abs_ = path_abspath(p);
    if (!strcmp(abs_, "/")) return abs_;
    char *dir = path_dirname(abs_);
    char *rdir = path_realpath(dir);
    char *res = path_join(rdir, path_basename(abs_));
    free(abs_); free(dir); free(rdir);
    return res;
}

static char *path_relpath(const char *path) {
    char *a = path_abspath(path), *c = path_abspath(".");
    SL as = {0}, cs = {0};
    char *sa = NULL, *sc = NULL;
    for (char *t = strtok_r(a, "/", &sa); t; t = strtok_r(NULL, "/", &sa)) sl_push(&as, xstrdup(t));
    for (char *t = strtok_r(c, "/", &sc); t; t = strtok_r(NULL, "/", &sc)) sl_push(&cs, xstrdup(t));
    size_t i = 0;
    while (i < as.n && i < cs.n && !strcmp(as.v[i], cs.v[i])) i++;
    Buf b = {0};
    for (size_t k = i; k < cs.n; k++) buf_add(&b, b.n ? "/.." : "..", b.n ? 3 : 2);
    for (size_t k = i; k < as.n; k++) {
        if (b.n) buf_add(&b, "/", 1);
        buf_add(&b, as.v[k], strlen(as.v[k]));
    }
    char *res = xstrdup(b.n ? buf_str(&b) : ".");
    free(b.d); sl_free(&as); sl_free(&cs); free(a); free(c);
    return res;
}

static int mkdir_p(const char *path, mode_t mode) {
    if (!path[0] || isdir(path)) return 0;
    char *tmp = xstrdup(path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(tmp, 0777) < 0 && errno != EEXIST) { int e = errno; free(tmp); errno = e; return -1; }
        *p = '/';
    }
    int rc = mkdir(tmp, mode);
    int e = errno;
    free(tmp);
    if (rc < 0 && e != EEXIST) { errno = e; return -1; }
    if (rc < 0 && !isdir(path)) { errno = EEXIST; return -1; }
    return 0;
}

static int rm_cb(const char *p, const struct stat *st, int flag, struct FTW *f) {
    (void)st; (void)flag; (void)f;
    remove(p);
    return 0;
}

static void rm_rf(const char *path) {
    if (islnk_dir(path)) nftw(path, rm_cb, 32, FTW_DEPTH | FTW_PHYS);
    else if (lexists(path)) unlink(path);
}

static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    Buf b = {0};
    char tmp[65536];
    size_t n;
    while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) buf_add(&b, tmp, n);
    bool err = ferror(f);
    fclose(f);
    if (err) { free(b.d); return NULL; }
    *len = b.n;
    return (char *)buf_str(&b);
}

static bool which(const char *cmd) {
    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin";
    char *copy = xstrdup(path), *save = NULL;
    bool found = false;
    for (char *d = strtok_r(copy, ":", &save); d && !found; d = strtok_r(NULL, ":", &save)) {
        char *p = path_join(d, cmd);
        struct stat st;
        found = stat(p, &st) == 0 && S_ISREG(st.st_mode) && access(p, X_OK) == 0;
        free(p);
    }
    free(copy);
    return found;
}

static char *str_replace_all(char *s, const char *key, const char *val) {
    Buf b = {0};
    size_t kl = strlen(key);
    for (const char *p = s; *p;) {
        if (!strncmp(p, key, kl)) { buf_add(&b, val, strlen(val)); p += kl; }
        else { buf_add(&b, p, 1); p++; }
    }
    char *res = xstrdup(buf_str(&b));
    free(b.d);
    free(s);
    return res;
}

static char *fill(const char *tmpl) {
    static const char *const kv[][2] = {
        {"@V4_DEST@", V4_DEST}, {"@GUEST_ROOT@", GUEST_ROOT}, {"@HOST_MOUNT@", HOST_MOUNT},
        {"@HOME_MOUNT@", HOME_MOUNT}, {"@TMP_MOUNT@", TMP_MOUNT}, {"@STATE_DIR@", STATE_DIR},
        {"@HOST_STAGING@", HOST_STAGING}, {"@BINFMT_DIR@", BINFMT_DIR},
        {"@BINFMT_MARKER@", BINFMT_MARKER}, {"@DISPATCH_DEST@", DISPATCH_DEST},
        {"@RUNTIME_SCRIPT@", RUNTIME_SCRIPT}};
    char *s = xstrdup(tmpl);
    for (size_t i = 0; i < sizeof kv / sizeof *kv; i++) s = str_replace_all(s, kv[i][0], kv[i][1]);
    return s;
}

static char *link_name(const char *tool) {
    if (!strcmp(tool, "cc11")) return xstrdup("v4-cc");
    if (!strcmp(tool, "v4dis")) return xstrdup("v4-disasm");
    if (!strcmp(tool, "dumpinfo")) return xstrdup("v4-dumpinfo");
    return xasprintf("v4-%s", tool);
}

static bool is_url(const char *t) {
    return starts_with(t, "http://") || starts_with(t, "https://") ||
           starts_with(t, "ftp://") || starts_with(t, "file://");
}

static void unescape_mountinfo(const char *in, char *out) {
    size_t n = strlen(in), j = 0;
    for (size_t i = 0; i < n;) {
        if (in[i] == '\\' && i + 3 < n && isdigit((unsigned char)in[i + 1]) &&
            isdigit((unsigned char)in[i + 2]) && isdigit((unsigned char)in[i + 3])) {
            out[j++] = (char)strtol((char[]){in[i + 1], in[i + 2], in[i + 3], 0}, NULL, 8);
            i += 4;
        } else {
            out[j++] = in[i++];
        }
    }
    out[j] = 0;
}

static bool is_mountpoint(const char *path) {
    char *real = path_realpath(path);
    bool found = false;
    FILE *f = fopen("/proc/self/mountinfo", "r");
    if (f) {
        char *line = NULL;
        size_t cap = 0;
        while (!found && getline(&line, &cap, f) > 0) {
            char *save = NULL, *tok = strtok_r(line, " \t\r\n", &save);
            for (int i = 0; tok && i < 4; i++) tok = strtok_r(NULL, " \t\r\n", &save);
            if (!tok) continue;
            char *dec = xmalloc(strlen(tok) + 1);
            unescape_mountinfo(tok, dec);
            found = !strcmp(dec, real);
            free(dec);
        }
        free(line);
        fclose(f);
    }
    free(real);
    return found;
}

static bool fs_supported(const char *name) {
    FILE *f = fopen("/proc/filesystems", "r");
    if (!f) return false;
    char *line = NULL;
    size_t cap = 0;
    bool found = false;
    while (!found && getline(&line, &cap, f) > 0) {
        char *last = NULL, *save = NULL;
        for (char *t = strtok_r(line, " \t\r\n", &save); t; t = strtok_r(NULL, " \t\r\n", &save)) last = t;
        found = last && !strcmp(last, name);
    }
    free(line);
    fclose(f);
    return found;
}

static bool valid_man_rel(const char *rel) {
    const char *slash = strchr(rel, '/');
    if (!slash) return false;
    const char *name = slash + 1;
    return starts_with(rel, "man") && *name && !strchr(name, '/') && strcmp(name, ".") && strcmp(name, "..");
}

static void human_bytes(double n, char *out, size_t sz) {
    static const char *const units[] = {"B", "KB", "MB", "GB"};
    for (int i = 0; i < 4; i++) {
        if (n < 1024 || i == 3) {
            if (i == 0) snprintf(out, sz, "%.0f B", n);
            else snprintf(out, sz, "%.1f %s", n, units[i]);
            return;
        }
        n /= 1024;
    }
}

static void human_time(double s, char *out, size_t sz) {
    if (s < 0) s = 0;
    if (s < 1.0) { snprintf(out, sz, "%.2fms", s * 1000); return; }
    if (s < 2.0) { snprintf(out, sz, "%.2fs", s); return; }
    int secs = (int)s, m = secs / 60, sec = secs % 60, h = m / 60;
    m %= 60;
    if (h) snprintf(out, sz, "%d:%02d:%02d", h, m, sec);
    else snprintf(out, sz, "%d:%02d", m, sec);
}
