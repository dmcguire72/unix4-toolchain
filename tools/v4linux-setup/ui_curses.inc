#ifdef V4_HAVE_NCURSES

#define CU_MIN_ROWS 12
#define CU_MIN_COLS 50

static struct {
    bool active;
    chtype ok, bad, warn, accent;
} CU;

typedef struct {
    const char *full, *empty, *rule, *ok, *bad, *warn, *run, *pend, *skip, *sel;
    const char *spin[10];
    int nspin;
} Glyphs;

static Glyphs cu_glyphs(void) {
    if (UI.uni)
        return (Glyphs){"\xe2\x96\x88", "\xe2\x96\x91", "\xe2\x94\x80", "\xe2\x9c\x94", "\xe2\x9c\x98", "!",
                        "\xe2\x96\xb6", "\xe2\x97\x8b", "\xe2\x80\x93", "\xe2\x80\xba",
                        {"\xe2\xa0\x8b", "\xe2\xa0\x99", "\xe2\xa0\xb9", "\xe2\xa0\xb8", "\xe2\xa0\xbc",
                         "\xe2\xa0\xb4", "\xe2\xa0\xa6", "\xe2\xa0\xa7", "\xe2\xa0\x87", "\xe2\xa0\x8f"}, 10};
    return (Glyphs){"#", "-", "-", "+", "x", "!", ">", ".", "-", ">", {"|", "/", "-", "\\"}, 4};
}

static bool cu_init(void) {
    setenv("ESCDELAY", "25", 0);
    SCREEN *scr = newterm(NULL, stdout, stdin);
    if (!scr) return false;
    set_term(scr);
    noecho();
    cbreak();
    keypad(stdscr, TRUE);
    curs_set(0);
#ifdef V4_NCURSESW
    UI.uni = terminal_is_utf8();
#else
    UI.uni = false;
#endif
    CU.ok = CU.bad = CU.warn = CU.accent = 0;
    if (has_colors()) {
        start_color();
        short bg = COLOR_BLACK;
        if (use_default_colors() != ERR) bg = -1;
        init_pair(1, COLOR_GREEN, bg);
        init_pair(2, COLOR_RED, bg);
        init_pair(3, COLOR_YELLOW, bg);
        init_pair(4, COLOR_CYAN, bg);
        CU.ok = COLOR_PAIR(1);
        CU.bad = COLOR_PAIR(2);
        CU.warn = COLOR_PAIR(3);
        CU.accent = COLOR_PAIR(4);
    }
    CU.active = true;
    return true;
}

static void cu_end(void) {
    if (!CU.active) return;
    CU.active = false;
    keypad(stdscr, FALSE);
    nocbreak();
    echo();
    endwin();
}

static void cu_put(int y, int x, const char *text, chtype attr) {
    int h, w;
    getmaxyx(stdscr, h, w);
    if (y < 0 || y >= h || x >= w - 1 || !text || !*text) return;
    size_t off = u8_off(text, (size_t)(w - x - 1));
    attrset(attr);
    mvaddnstr(y, x, text, (int)off);
    attrset(A_NORMAL);
}

static chtype cu_status_attr(int status) {
    switch (status) {
    case DONE: return CU.ok;
    case WARN: return CU.warn;
    case FAILED: return CU.bad;
    case RUNNING: return CU.accent;
    case SKIPPED:
    case PENDING: return A_DIM;
    }
    return 0;
}

typedef struct { char *text; chtype attr; } Row;
typedef struct { Row *v; size_t n, cap; } Rows;

static void rows_add(Rows *r, char *text, chtype attr) {
    if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 32; r->v = xrealloc(r->v, r->cap * sizeof *r->v); }
    r->v[r->n++] = (Row){text, attr};
}

static void rows_free(Rows *r) {
    for (size_t i = 0; i < r->n; i++) free(r->v[i].text);
    free(r->v);
    memset(r, 0, sizeof *r);
}

static void cu_draw(bool final) {
    Glyphs g = cu_glyphs();
    erase();
    int h, w;
    getmaxyx(stdscr, h, w);
    if (h < CU_MIN_ROWS || w < CU_MIN_COLS) {
        char tot[32];
        cu_put(0, 0, "Terminal too small, enlarge it to see progress.", 0);
        snprintf(tot, sizeof tot, "Total: %d%%", (int)(model_overall() * 100));
        cu_put(1, 0, tot, 0);
        refresh();
        return;
    }

    LOCK();
    const char *result = M.result;
    const char *status;
    chtype attr;
    if (result && !strcmp(result, "ok")) { status = "installation complete"; attr = CU.ok | A_BOLD; }
    else if (result && !strcmp(result, "failed")) { status = "installation failed"; attr = CU.bad | A_BOLD; }
    else if (result && !strcmp(result, "cancelled")) { status = "cancelled"; attr = CU.warn | A_BOLD; }
    else if (M.cancelled) { status = "cancelling..."; attr = CU.warn | A_BOLD; }
    else { status = "installing..."; attr = CU.accent | A_BOLD; }
    bool r_ok = result && !strcmp(result, "ok"), r_failed = result && !strcmp(result, "failed"),
         r_cancelled = result && !strcmp(result, "cancelled");

    cu_put(0, 2, M.title, A_BOLD);
    cu_put(0, w - 2 - (int)strlen(status), status, attr);
    int y = 1;
    if (M.subtitle && h >= 16) {
        char *c = u8_clip(M.subtitle, (size_t)(w - 6));
        cu_put(1, 2, c, A_DIM);
        free(c);
        y = 2;
    }
    y += 1;

    double frac = model_overall();
    char tail[64], tm[32];
    human_time(model_elapsed(), tm, sizeof tm);
    snprintf(tail, sizeof tail, " %3d%%  %s", (int)(frac * 100), tm);
    int bar_w = w - 6 - (int)strlen(tail) - 10;
    if (bar_w < 10) bar_w = 10;
    cu_put(y, 2, "Total ", A_DIM);
    chtype bar_attr = r_failed ? CU.bad : r_ok ? CU.ok : CU.accent;
    char *bar = ascii_bar(frac, bar_w, g.full, g.empty);
    cu_put(y, 10, bar, bar_attr);
    free(bar);
    cu_put(y, 10 + bar_w, tail, 0);
    y += 2;

    if (!r_ok) {
        int reserve = 0;
        if (r_failed || r_cancelled) {
            SL wl = {0};
            wrap_text(M.error[0] ? M.error : "Cancelled.", (size_t)(w - 8 < 20 ? 20 : w - 8), &wl);
            reserve = (wl.n < 3 ? (int)wl.n : 3) + 2;
            sl_free(&wl);
        }
        int limit = h - 3 - reserve;
        if (limit < y + 2) limit = y + 2;
        int room = limit - y < 1 ? 1 : limit - y;
        int focus = -1;
        for (int i = 0; i < M.nsteps && focus < 0; i++)
            if (M.steps[i].status == RUNNING || M.steps[i].status == FAILED) focus = i;
        if (focus < 0) {
            for (int i = 0; i < M.nsteps && focus < 0; i++) if (M.steps[i].status == PENDING) focus = i;
            if (focus < 0) focus = M.nsteps - 1;
        }
        int first = 0;
        while (first < focus) {
            int used = (focus - first + 1) + (M.steps[focus].status == RUNNING ? 1 : 0);
            if (used <= room) break;
            first++;
        }
        for (int i = first; i < M.nsteps; i++) {
            if (y >= limit) break;
            Step *st = &M.steps[i];
            const char *glyph = st->status == DONE ? g.ok : st->status == WARN ? g.warn :
                                st->status == FAILED ? g.bad : st->status == SKIPPED ? g.skip :
                                st->status == PENDING ? g.pend : g.run;
            if (st->status == RUNNING && !result) glyph = g.spin[(long)(now_mono() * 10) % g.nspin];
            chtype sa = cu_status_attr(st->status);
            char right[32] = "";
            if ((IS_FINISHED(st->status) || st->status == FAILED) && st->t0) human_time(step_elapsed(st), right, sizeof right);
            char *full = (st->note[0] && st->status != RUNNING) ? xasprintf("%s  %s", st->title, st->note) : xstrdup(st->title);
            char *title = u8_clip(full, (size_t)(w - 14 - (int)strlen(right) < 0 ? 0 : w - 14 - (int)strlen(right)));
            char *gl = xasprintf("%s ", glyph);
            cu_put(y, 2, gl, sa);
            cu_put(y, 4, title, st->status == RUNNING ? A_BOLD : (st->status == PENDING || st->status == SKIPPED) ? A_DIM : 0);
            cu_put(y, w - 2 - (int)strlen(right), right, A_DIM);
            free(full); free(title); free(gl);
            y++;
            if (st->status == RUNNING && y < limit) {
                int inner = w - 56 < 24 ? w - 56 : 24;
                if (inner < 8) inner = 8;
                char *line_bar, pct[16] = "";
                if (st->frac < 0) {
                    int pos = (int)((long)(now_mono() * 12) % (inner > 1 ? inner : 1));
                    Buf b = {0};
                    bool *cells = xmalloc((size_t)inner * sizeof *cells);
                    for (int k = 0; k < inner; k++) cells[k] = false;
                    for (int k = 0; k < 4; k++) cells[(pos + k) % inner] = true;
                    for (int k = 0; k < inner; k++) buf_add(&b, cells[k] ? g.full : g.empty, strlen(cells[k] ? g.full : g.empty));
                    line_bar = xstrdup(buf_str(&b));
                    free(b.d); free(cells);
                } else {
                    line_bar = ascii_bar(st->frac, inner, g.full, g.empty);
                    snprintf(pct, sizeof pct, "%3d%%  ", (int)(st->frac * 100));
                }
                cu_put(y, 4, line_bar, CU.accent);
                free(line_bar);
                int x = 4 + inner + 2;
                char *d = xasprintf("%s%s", pct, st->detail);
                char *dc = u8_clip(d, (size_t)(w - x - 2 < 0 ? 0 : w - x - 2));
                cu_put(y, x, dc, 0);
                free(d); free(dc);
                y++;
            }
        }
        y += 1;
    }

    int rows = h - 2 - y, avail = rows - 1;
    Rows head = {0}, body = {0};
    const char *title = "Log";
    if (r_ok) {
        title = "Summary";
        size_t width = 0;
        for (int i = 0; i < M.nsummary; i++) if (u8_len(M.summary[i].k) > width) width = u8_len(M.summary[i].k);
        for (int i = 0; i < M.nsummary; i++) {
            char *k = u8_ljust(M.summary[i].k, (long)width);
            rows_add(&head, xasprintf("%s  %s", k, M.summary[i].v), 0);
            free(k);
        }
        for (int i = 0; i < M.nwarn; i++) rows_add(&head, xasprintf("%s %s", g.warn, M.warnings[i]), CU.warn);
        if (M.nfooter) {
            rows_add(&head, xstrdup(""), 0);
            for (int i = 0; i < M.nfooter; i++) rows_add(&head, xstrdup(M.footer[i]), A_DIM);
        }
    } else if (r_failed || r_cancelled) {
        title = r_failed ? "Error" : "Cancelled";
        const char *text = M.error[0] ? M.error :
            r_cancelled ? "Nothing was left mounted. Files already copied are harmless; run the installer again to finish." : "";
        chtype color = r_failed ? CU.bad : CU.warn;
        SL wl = {0};
        wrap_text(text, (size_t)(w - 8 < 20 ? 20 : w - 8), &wl);
        for (size_t i = 0; i < wl.n; i++) rows_add(&head, xstrdup(wl.v[i]), color);
        sl_free(&wl);
        rows_add(&head, xstrdup(""), 0);
    }
    if (!r_ok) {
        int want = avail - (int)head.n;
        if (want > M.log_n) want = M.log_n;
        for (int i = M.log_n - (want > 0 ? want : 0); i < M.log_n && want > 0; i++)
            rows_add(&body, u8_clip(M.logbuf[(M.log_head + i) % LOGMAX], (size_t)(w - 8 < 0 ? 0 : w - 8)), A_DIM);
    }
    UNLOCK();

    if (rows >= 3) {
        Buf rule = {0};
        for (int i = 0; i < 2; i++) buf_add(&rule, g.rule, strlen(g.rule));
        buf_add(&rule, " ", 1);
        buf_add(&rule, title, strlen(title));
        buf_add(&rule, " ", 1);
        for (int i = 0; i < w - 10 - (int)strlen(title); i++) buf_add(&rule, g.rule, strlen(g.rule));
        cu_put(y, 2, buf_str(&rule), A_DIM);
        free(rule.d);
        y++;
        size_t nhead = head.n < (size_t)avail ? head.n : (size_t)(avail > 0 ? avail : 0);
        for (size_t i = 0; i < nhead; i++) cu_put(y++, 4, head.v[i].text, head.v[i].attr);
        if (avail > (int)nhead) {
            size_t room = (size_t)avail - nhead, start = body.n > room ? body.n - room : 0;
            for (size_t i = start; i < body.n; i++) cu_put(y++, 4, body.v[i].text, body.v[i].attr);
        }
    }
    rows_free(&head);
    rows_free(&body);

    cu_put(h - 1, 2, final ? "Press any key to exit" : "Ctrl-C to cancel", A_DIM);
    refresh();
}

static int cu_menu(const char *title, const char *subtitle, const char *const *labels,
                   const char *const *descs, int n, int def) {
    Glyphs g = cu_glyphs();
    int sel = def;
    timeout(-1);
    clear();
    for (;;) {
        erase();
        int h, w;
        getmaxyx(stdscr, h, w);
        int y = 1;
        cu_put(y, 2, title, A_BOLD | CU.accent);
        y += 2;
        if (subtitle && *subtitle) {
            SL wl = {0};
            wrap_text(subtitle, (size_t)(w - 6 < 20 ? 20 : w - 6), &wl);
            for (size_t i = 0; i < wl.n; i++) cu_put(y++, 2, wl.v[i], 0);
            sl_free(&wl);
            y++;
        }
        for (int i = 0; i < n; i++) {
            chtype a = i == sel ? (A_REVERSE | A_BOLD) : 0;
            char *raw = xasprintf(" %s %d. %s", i == sel ? g.sel : " ", i + 1, labels[i]);
            char *padded = u8_ljust(raw, w - 6);
            char *clipped = u8_clip(padded, (size_t)(w - 5 < 0 ? 0 : w - 5));
            cu_put(y++, 2, clipped, a);
            free(raw); free(padded); free(clipped);
            if (descs && descs[i] && *descs[i]) {
                SL wl = {0};
                wrap_text(descs[i], (size_t)(w - 12 < 20 ? 20 : w - 12), &wl);
                for (size_t k = 0; k < wl.n; k++) cu_put(y++, 8, wl.v[k], A_DIM);
                sl_free(&wl);
            }
        }
        cu_put(h - 2, 2, UI.uni ? "\xe2\x86\x91/\xe2\x86\x93 select   Enter confirm   q cancel"
                                : "Up/Down select   Enter confirm   q cancel", A_DIM);
        refresh();
        int ch = getch();
        if (g_cancel) return -1;
        if (ch == KEY_UP || ch == 'k') sel = (sel + n - 1) % n;
        else if (ch == KEY_DOWN || ch == 'j') sel = (sel + 1) % n;
        else if (ch >= '1' && ch <= '9' && ch - '1' < n) sel = ch - '1';
        else if (ch == KEY_ENTER || ch == 10 || ch == 13) return sel;
        else if (ch == 'q' || ch == 'Q' || ch == 27 || ch == 3) return -1;
    }
}

static volatile int g_worker_done;
static void execute(void);

static void *worker_main(void *arg) {
    (void)arg;
    execute();
    __atomic_store_n(&g_worker_done, 1, __ATOMIC_RELEASE);
    return NULL;
}

static void cu_run(void) {
    pthread_t th;
    clear();
    if (pthread_create(&th, NULL, worker_main, NULL) != 0) {
        m_finish("failed", "cannot start the installer thread");
        return;
    }
    timeout(100);
    while (!__atomic_load_n(&g_worker_done, __ATOMIC_ACQUIRE)) {
        cu_draw(false);
        getch();
        if (g_cancel) M.cancelled = 1;
    }
    pthread_join(th, NULL);
    if (!M.result) m_finish("failed", "installer stopped unexpectedly");
    timeout(-1);
    for (;;) {
        cu_draw(true);
        int ch = getch();
        if (ch != KEY_RESIZE) break;
        clear();
    }
}

static bool cu_usable(bool plain) {
    if (plain || !isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) return false;
    const char *term = getenv("TERM");
    if (!term || !*term || !strcmp(term, "dumb")) return false;
    int cols, lines;
    term_size(&cols, &lines);
    return lines >= CU_MIN_ROWS && cols >= CU_MIN_COLS;
}

#else

static bool cu_init(void) { return false; }
static void cu_end(void) {}
static bool cu_usable(bool plain) { (void)plain; return false; }
static void cu_run(void) {}
static int cu_menu(const char *t, const char *s, const char *const *l, const char *const *d, int n, int def) {
    (void)t; (void)s; (void)l; (void)d; (void)n; (void)def;
    return -1;
}
static void execute(void);

#endif
