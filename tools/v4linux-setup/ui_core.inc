enum { PENDING, RUNNING, DONE, WARN, FAILED, SKIPPED };
#define IS_FINISHED(s) ((s) == DONE || (s) == WARN || (s) == SKIPPED)
#define LOGMAX 500

typedef struct {
    const char *key;
    char *title;
    double weight;
    int status;
    double frac;
    char detail[512], note[512];
    double t0, t1;
} Step;

typedef struct { char *k, *v; } KV;

static struct {
    pthread_mutex_t lock;
    const char *title;
    char *subtitle;
    Step steps[16];
    int nsteps, cur, failed;
    char *logbuf[LOGMAX];
    int log_head, log_n;
    FILE *logfile;
    double t0, t1;
    volatile int cancelled;
    const char *result;
    char error[2048];
    KV summary[16];
    int nsummary;
    char *footer[4];
    int nfooter;
    char *warnings[32];
    int nwarn;
} M = {.lock = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP, .cur = -1, .failed = -1};

enum { UI_PLAIN, UI_CURSES };

static struct {
    int mode;
    bool verbose, tty, uni, line_open;
    double last_draw;
} UI;

#define LOCK()   pthread_mutex_lock(&M.lock)
#define UNLOCK() pthread_mutex_unlock(&M.lock)

static bool terminal_is_utf8(void) {
    const char *term = getenv("TERM");
    if (term && !strcmp(term, "linux")) return false;
    const char *cs = nl_langinfo(CODESET);
    if (!cs) return false;
    char norm[32];
    size_t j = 0;
    for (const char *p = cs; *p && j + 1 < sizeof norm; p++)
        if (*p != '-') norm[j++] = (char)toupper((unsigned char)*p);
    norm[j] = 0;
    return !strcmp(norm, "UTF8");
}

static void term_size(int *cols, int *lines) {
    int c = 0, l = 0;
    const char *e;
    if ((e = getenv("COLUMNS")) && atoi(e) > 0) c = atoi(e);
    if ((e = getenv("LINES")) && atoi(e) > 0) l = atoi(e);
    struct winsize ws;
    if ((!c || !l) && ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        if (!c && ws.ws_col > 0) c = ws.ws_col;
        if (!l && ws.ws_row > 0) l = ws.ws_row;
    }
    *cols = c ? c : 80;
    *lines = l ? l : 24;
}

static int term_width(void) {
    int c, l;
    term_size(&c, &l);
    return c - 1 < 40 ? 40 : c - 1;
}

static size_t u8_len(const char *s) {
    size_t n = 0;
    for (; *s; s++) if (((unsigned char)*s & 0xC0) != 0x80) n++;
    return n;
}

static size_t u8_off(const char *s, size_t cps) {
    size_t i = 0, n = 0;
    while (s[i]) {
        if (((unsigned char)s[i] & 0xC0) != 0x80) {
            if (n == cps) break;
            n++;
        }
        i++;
    }
    return i;
}

__attribute__((unused)) static char *u8_clip(const char *text, size_t width) {
    if (u8_len(text) <= width) return xstrdup(text);
    size_t keep = width > 0 ? width - 1 : 0;
    return xasprintf("%.*s%s", (int)u8_off(text, keep), text, UI.uni ? "\xe2\x80\xa6" : "~");
}

static char *u8_ljust(const char *s, long width) {
    long n = (long)u8_len(s);
    return xasprintf("%s%*s", s, n < width ? (int)(width - n) : 0, "");
}

static long round_half_even(double x) {
    long i = (long)x;
    double d = x - (double)i;
    if (d < 0.5) return i;
    if (d > 0.5) return i + 1;
    return i % 2 == 0 ? i : i + 1;
}

static char *ascii_bar(double frac, long width, const char *full, const char *empty) {
    if (frac < 0) frac = 0;
    if (frac > 1) frac = 1;
    long filled = round_half_even(frac * (double)width);
    Buf b = {0};
    for (long i = 0; i < width; i++) {
        const char *g = i < filled ? full : empty;
        buf_add(&b, g, strlen(g));
    }
    char *res = xstrdup(buf_str(&b));
    free(b.d);
    return res;
}

static void wrap_text(const char *text, size_t width, SL *out) {
    if (width < 1) width = 1;
    char *copy = xstrdup(text), *save = NULL;
    Buf line = {0};
    size_t cols = 0;
    for (char *w = strtok_r(copy, " \t\r\n", &save); w; w = strtok_r(NULL, " \t\r\n", &save)) {
        size_t n = u8_len(w);
        if (n > width) {
            if (cols) { sl_push(out, xstrdup(buf_str(&line))); line.n = 0; cols = 0; }
            while (n > width) {
                size_t off = u8_off(w, width);
                sl_push(out, xasprintf("%.*s", (int)off, w));
                w += off;
                n -= width;
            }
        }
        if (cols && cols + 1 + n > width) { sl_push(out, xstrdup(buf_str(&line))); line.n = 0; cols = 0; }
        if (cols) { buf_add(&line, " ", 1); cols++; }
        buf_add(&line, w, strlen(w));
        cols += n;
    }
    if (cols) sl_push(out, xstrdup(buf_str(&line)));
    free(line.d);
    free(copy);
}

static double step_elapsed(const Step *s) {
    if (!s->t0) return 0;
    return (s->t1 ? s->t1 : now_mono()) - s->t0;
}

static double model_elapsed(void) { return (M.t1 ? M.t1 : now_mono()) - M.t0; }

__attribute__((unused)) static double model_overall(void) {
    LOCK();
    double total = 0, done = 0;
    for (int i = 0; i < M.nsteps; i++) {
        total += M.steps[i].weight;
        if (IS_FINISHED(M.steps[i].status)) done += M.steps[i].weight;
    }
    if (total == 0) total = 1;
    if (M.cur >= 0 && M.steps[M.cur].frac >= 0) {
        double f = M.steps[M.cur].frac;
        done += M.steps[M.cur].weight * (f > 1 ? 1 : f);
    }
    UNLOCK();
    return done / total > 1 ? 1 : done / total;
}
