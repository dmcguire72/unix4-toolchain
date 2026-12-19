static void ui_close_line(void) {
    if (UI.line_open) { putchar('\n'); UI.line_open = false; }
    fflush(stdout);
}

static void step_prefix(int idx, char *out, size_t sz) {
    snprintf(out, sz, "[%d/%d] %s", idx + 1, M.nsteps, M.steps[idx].title);
}

static void plain_draw(int idx, bool force) {
    double now = now_mono();
    if (!force && now - UI.last_draw < 0.1) return;
    UI.last_draw = now;
    Step *s = &M.steps[idx];
    char head[256], line[1280];
    step_prefix(idx, head, sizeof head);
    if (s->frac < 0) {
        snprintf(line, sizeof line, "%s  %s", head, s->detail);
    } else {
        char *bar = ascii_bar(s->frac, 20, "#", "-");
        snprintf(line, sizeof line, "%s  [%s] %3d%%  %s", head, bar, (int)(s->frac * 100), s->detail);
        free(bar);
    }
    fputs("\r\033[K", stdout);
    size_t off = u8_off(line, (size_t)term_width());
    fwrite(line, 1, off, stdout);
    fflush(stdout);
    UI.line_open = true;
}

static void plain_begin(int idx) {
    ui_close_line();
    char head[256];
    step_prefix(idx, head, sizeof head);
    if (UI.tty && !UI.verbose) {
        plain_draw(idx, true);
    } else if (UI.verbose) {
        printf("%s ...\n", head);
        fflush(stdout);
    } else {
        printf("%s ... ", head);
        fflush(stdout);
        UI.line_open = true;
    }
}

static void plain_update(int idx) {
    if (UI.tty && !UI.verbose) plain_draw(idx, false);
}

static void plain_end(int idx) {
    Step *s = &M.steps[idx];
    const char *tag = s->status == DONE ? "done" : s->status == WARN ? "done with warnings" : "FAILED";
    char note[600] = "", tm[32], head[256], line[1500];
    if (s->note[0]) snprintf(note, sizeof note, " (%s)", s->note);
    human_time(step_elapsed(s), tm, sizeof tm);
    step_prefix(idx, head, sizeof head);
    if (UI.tty && !UI.verbose) {
        snprintf(line, sizeof line, "%s ... %s%s [%s]", head, tag, note, tm);
        fputs("\r\033[K", stdout);
        fwrite(line, 1, u8_off(line, (size_t)term_width()), stdout);
        putchar('\n');
    } else if (UI.verbose) {
        printf("%s ... %s%s [%s]\n", head, tag, note, tm);
    } else {
        printf("%s%s [%s]\n", tag, note, tm);
    }
    fflush(stdout);
    UI.line_open = false;
}

static void plain_skip(int idx) {
    ui_close_line();
    Step *s = &M.steps[idx];
    printf("[%d/%d] %s ... skipped%s%s%s\n", idx + 1, M.nsteps, s->title,
           s->note[0] ? " (" : "", s->note, s->note[0] ? ")" : "");
    fflush(stdout);
}

static void plain_log(const char *text) {
    if (!UI.verbose || !strncmp(text, "==", 2)) return;
    ui_close_line();
    printf("    %s\n", text);
    fflush(stdout);
}
