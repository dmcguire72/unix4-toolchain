static void add_log_locked(const char *text) {
    char *copy = xstrdup(text);
    if (M.log_n == LOGMAX) {
        free(M.logbuf[M.log_head]);
        M.logbuf[M.log_head] = copy;
        M.log_head = (M.log_head + 1) % LOGMAX;
    } else {
        M.logbuf[(M.log_head + M.log_n++) % LOGMAX] = copy;
    }
    if (M.logfile) {
        char stamp[16];
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);
        if (fprintf(M.logfile, "%s %s\n", stamp, text) < 0 || fflush(M.logfile) != 0) {
            fclose(M.logfile);
            M.logfile = NULL;
        }
    }
}

static void m_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void m_log(const char *fmt, ...) {
    char text[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    LOCK();
    add_log_locked(text);
    UNLOCK();
    if (UI.mode == UI_PLAIN) plain_log(text);
}

static void m_begin(int idx) {
    char text[600];
    LOCK();
    Step *s = &M.steps[idx];
    s->status = RUNNING;
    s->t0 = now_mono();
    s->frac = -1;
    s->detail[0] = 0;
    M.cur = idx;
    snprintf(text, sizeof text, "== %s", s->title);
    add_log_locked(text);
    UNLOCK();
    if (UI.mode == UI_PLAIN) { plain_log(text); plain_begin(idx); }
}

static void m_update(double frac, const char *detail_fmt, ...) __attribute__((format(printf, 2, 3)));
static void m_update(double frac, const char *detail_fmt, ...) {
    LOCK();
    int idx = M.cur;
    if (idx < 0) { UNLOCK(); return; }
    va_list ap;
    va_start(ap, detail_fmt);
    vsnprintf(M.steps[idx].detail, sizeof M.steps[idx].detail, detail_fmt, ap);
    va_end(ap);
    M.steps[idx].frac = frac;
    UNLOCK();
    if (UI.mode == UI_PLAIN) plain_update(idx);
}

static void m_end(int status, const char *note) {
    char text[600] = "";
    LOCK();
    int idx = M.cur;
    if (idx < 0) { UNLOCK(); return; }
    Step *s = &M.steps[idx];
    s->status = status;
    snprintf(s->note, sizeof s->note, "%s", note ? note : "");
    s->t1 = now_mono();
    if (status == FAILED) M.failed = idx;
    if (IS_FINISHED(status)) s->frac = 1.0;
    M.cur = -1;
    if (s->note[0]) { snprintf(text, sizeof text, "   %s", s->note); add_log_locked(text); }
    UNLOCK();
    if (UI.mode == UI_PLAIN) { if (text[0]) plain_log(text); plain_end(idx); }
}

static void m_skip(int idx, const char *note) {
    char text[700];
    LOCK();
    Step *s = &M.steps[idx];
    s->status = SKIPPED;
    snprintf(s->note, sizeof s->note, "%s", note ? note : "");
    snprintf(text, sizeof text, "== %s (skipped%s%s)", s->title, s->note[0] ? ": " : "", s->note);
    add_log_locked(text);
    UNLOCK();
    if (UI.mode == UI_PLAIN) plain_skip(idx);
}

static void m_warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void m_warn(const char *fmt, ...) {
    char text[1024], line[1100];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    LOCK();
    if (M.nwarn < 32) M.warnings[M.nwarn++] = xstrdup(text);
    snprintf(line, sizeof line, "warning: %s", text);
    add_log_locked(line);
    UNLOCK();
    if (UI.mode == UI_PLAIN) plain_log(line);
}

static void m_finish(const char *result, const char *error) {
    LOCK();
    M.result = result;
    M.t1 = now_mono();
    snprintf(M.error, sizeof M.error, "%s", error ? error : "");
    UNLOCK();
    if (UI.mode == UI_PLAIN) ui_close_line();
}

static void m_summary(const char *k, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void m_summary(const char *k, const char *fmt, ...) {
    if (M.nsummary >= 16) return;
    va_list ap;
    va_start(ap, fmt);
    char *v;
    if (vasprintf(&v, fmt, ap) < 0) exit(1);
    va_end(ap);
    M.summary[M.nsummary].k = xstrdup(k);
    M.summary[M.nsummary++].v = v;
}

static int step_index(const char *key) {
    for (int i = 0; i < M.nsteps; i++)
        if (!strcmp(M.steps[i].key, key)) return i;
    return -1;
}

static void add_step(const char *key, const char *title, double weight) {
    M.steps[M.nsteps] = (Step){.key = key, .title = (char *)title, .weight = weight, .status = PENDING, .frac = -1};
    M.nsteps++;
}

static void format_result(void) {
    const char *ok = UI.uni ? "\xe2\x9c\x93" : "OK";
    const char *bad = UI.uni ? "\xe2\x9c\x97" : "FAILED";
    char tm[32];
    human_time(model_elapsed(), tm, sizeof tm);
    if (!strcmp(M.result, "ok")) {
        printf("%s Installation complete in %s\n", ok, tm);
        if (M.nsummary) {
            size_t width = 0;
            for (int i = 0; i < M.nsummary; i++)
                if (u8_len(M.summary[i].k) > width) width = u8_len(M.summary[i].k);
            putchar('\n');
            for (int i = 0; i < M.nsummary; i++) {
                char *k = u8_ljust(M.summary[i].k, (long)width);
                printf("  %s  %s\n", k, M.summary[i].v);
                free(k);
            }
        }
    } else if (!strcmp(M.result, "cancelled")) {
        puts("Installation cancelled.");
    } else {
        if (M.failed >= 0) printf("%s Installation failed while running '%s'\n", bad, M.steps[M.failed].title);
        else printf("%s Installation failed\n", bad);
        if (M.error[0]) {
            SL lines = {0};
            wrap_text(M.error, 76, &lines);
            putchar('\n');
            for (size_t i = 0; i < lines.n; i++) printf("  %s\n", lines.v[i]);
            sl_free(&lines);
        }
    }
    if (M.nwarn) {
        putchar('\n');
        for (int i = 0; i < M.nwarn; i++) printf("  ! %s\n", M.warnings[i]);
    }
    if (M.nfooter) {
        putchar('\n');
        for (int i = 0; i < M.nfooter; i++) puts(M.footer[i]);
    }
}
