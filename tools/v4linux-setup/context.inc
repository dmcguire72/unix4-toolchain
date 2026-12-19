typedef struct {
    const char *bin_dir;
    const char *root;
    const char *variant;
    const char *cache_dir;
    const char *destdir;
    bool redownload, no_redownload, yes, plain, verbose, dry_run;
} Args;

enum { KIND_LOCAL, KIND_CACHE, KIND_URL };

typedef struct {
    char *bin_dir;
    int kind;
    char *local_root, *url, *mirror_url, *variant, *cache_dir;
    bool download, replace_active;
} Plan;

typedef struct { char *page, *rel; } ManPage;

static struct {
    Args a;
    Plan plan;
    char *destdir;
    char *here;
    bool dry, is_root, systemd, activating, undo_deactivate;
    SL temp;
    char *v4_source, *archive, *bin_src, *magic_src, *uninstall_script, *uninstall_boot, *man_src;
    ManPage *man_pages;
    size_t nman;
    int man_count;
} I;

typedef struct { int status; char note[256]; } Out;

static char *D(const char *path) {
    return I.destdir[0] ? xasprintf("%s%s", I.destdir, path) : xstrdup(path);
}

static int sh(bool check, double timeout, int *rc_out, char **out_str, const char *cmd, ...) {
    char *argv[16];
    int argc = 0;
    va_list ap;
    va_start(ap, cmd);
    for (const char *a = cmd; a && argc < 15; a = va_arg(ap, const char *)) argv[argc++] = (char *)a;
    va_end(ap);
    argv[argc] = NULL;

    Buf line = {0};
    for (int i = 0; i < argc; i++) {
        bool plain = argv[i][0] && strspn(argv[i], "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789@%+=:,./-_") == strlen(argv[i]);
        if (i) buf_add(&line, " ", 1);
        if (plain) buf_add(&line, argv[i], strlen(argv[i]));
        else {
            buf_add(&line, "'", 1);
            for (const char *c = argv[i]; *c; c++) {
                if (*c == '\'') buf_add(&line, "'\"'\"'", 5);
                else buf_add(&line, c, 1);
            }
            buf_add(&line, "'", 1);
        }
    }
    m_log("$ %s", buf_str(&line));
    free(line.d);

    if (rc_out) *rc_out = 0;
    if (out_str) *out_str = xstrdup("");
    if (I.dry) return E_OK;

    Proc p;
    if (proc_start(argv, PM_BOTH, &p) < 0) {
        if (errno == ENOENT) return fail("required command not found: %s", argv[0]);
        return fail("cannot run %s: %s", argv[0], strerror(errno));
    }
    Buf buf = {0};
    int status = 0;
    int rc = proc_collect(&p, &buf, timeout, &status);
    if (rc) { free(buf.d); return rc; }
    if (status == -1000) { free(buf.d); return fail("'%s' timed out after %.0fs", argv[0], timeout); }

    char *text = xstrdup(buf_str(&buf));
    free(buf.d);
    strip_inplace(text);
    char *copy = xstrdup(text), *save = NULL;
    for (char *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        size_t n = strlen(l);
        if (n && l[n - 1] == '\r') l[n - 1] = 0;
        m_log("  %s", l);
    }
    free(copy);
    if (check && status) {
        char *last = text[0] ? last_line(text) : xstrdup("no output");
        int r = fail("'%s%s%s' failed (exit %d): %s", argv[0], argc > 1 ? " " : "", argc > 1 ? argv[1] : "", status, last);
        free(last); free(text);
        return r;
    }
    if (rc_out) *rc_out = status;
    if (out_str) { free(*out_str); *out_str = text; } else free(text);
    return E_OK;
}
