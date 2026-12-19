typedef struct { double t0, last_t, last_done, rate; } DlProg;

static void dl_start(DlProg *p) { memset(p, 0, sizeof *p); p->t0 = p->last_t = now_mono(); }

static void dl_progress(DlProg *p, double done, double total) {
    double now = now_mono();
    if (now - p->last_t < 0.25) return;
    double inst = (done - p->last_done) / (now - p->last_t);
    p->rate = p->rate == 0 ? inst : 0.7 * p->rate + 0.3 * inst;
    p->last_t = now;
    p->last_done = done;
    char a[32], b[32], r[32], eta[32], detail[256];
    human_bytes(done, a, sizeof a);
    snprintf(detail, sizeof detail, "%s", a);
    if (total > 0) {
        human_bytes(total, b, sizeof b);
        snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " / %s", b);
    }
    if (p->rate > 0) {
        human_bytes(p->rate, r, sizeof r);
        snprintf(detail + strlen(detail), sizeof detail - strlen(detail), "  %s/s", r);
        if (total > 0) {
            human_time((total - done) / p->rate, eta, sizeof eta);
            snprintf(detail + strlen(detail), sizeof detail - strlen(detail), "  ETA %s", eta);
        }
    }
    m_update(total > 0 ? done / total : -1, "%s", detail);
}

static int check_downloaded(const char *path, double total, DlProg *prog, double *size_out,
                            char *errbuf, size_t errsz) {
    struct stat st;
    double done = stat(path, &st) == 0 ? (double)st.st_size : 0;
    if (total > 0 && done != total) {
        snprintf(errbuf, errsz, "incomplete download (%.0f of %.0f bytes)", done, total);
        return E_FAIL;
    }
    if (done == 0) { snprintf(errbuf, errsz, "server returned an empty file"); return E_FAIL; }
    m_log("downloaded %.0f bytes in %.1fs", done, now_mono() - prog->t0);
    *size_out = done;
    return E_OK;
}

#ifdef V4_HAVE_CURL

typedef struct { FILE *fp; DlProg prog; } CurlCtx;

static size_t curl_write_cb(char *p, size_t size, size_t nmemb, void *ud) {
    return fwrite(p, size, nmemb, ((CurlCtx *)ud)->fp);
}

static int curl_xfer_cb(void *ud, curl_off_t dltotal, curl_off_t dlnow, curl_off_t ultotal, curl_off_t ulnow) {
    (void)ultotal; (void)ulnow;
    if (g_cancel) return 1;
    dl_progress(&((CurlCtx *)ud)->prog, (double)dlnow, (double)dltotal);
    return 0;
}

static int fetch(const char *url, const char *path, double *size_out, char *errbuf, size_t errsz) {
    static bool global_init;
    if (!global_init) { curl_global_init(CURL_GLOBAL_DEFAULT); global_init = true; }
    CURL *h = curl_easy_init();
    if (!h) return fail("cannot initialise libcurl");
    CurlCtx ctx;
    dl_start(&ctx.prog);
    ctx.fp = fopen(path, "wb");
    if (!ctx.fp) { int e = errno; curl_easy_cleanup(h); return fail("cannot write %s: %s", path, strerror(e)); }
    char ebuf[CURL_ERROR_SIZE] = "";
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "v4linux-setup");
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 30L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, ebuf);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, curl_xfer_cb);
    curl_easy_setopt(h, CURLOPT_XFERINFODATA, &ctx);
    CURLcode cc = curl_easy_perform(h);
    curl_off_t cl = -1;
    curl_easy_getinfo(h, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
    int werr = fclose(ctx.fp);
    curl_easy_cleanup(h);
    if (cc == CURLE_ABORTED_BY_CALLBACK && g_cancel) return E_CANCEL;
    if (cc != CURLE_OK) {
        snprintf(errbuf, errsz, "%s", ebuf[0] ? ebuf : curl_easy_strerror(cc));
        return E_FAIL;
    }
    if (werr != 0) return fail("cannot write %s: %s", path, strerror(errno));
    return check_downloaded(path, cl > 0 ? (double)cl : 0, &ctx.prog, size_out, errbuf, errsz);
}

#define DOWNLOAD_BACKEND "libcurl"

#else

static double probe_length(const char *url) {
    if (!which("curl")) return 0;
    Proc p;
    char *argv[] = {"curl", "-sIL", "--connect-timeout", "15", "--max-time", "30", "-A", "v4linux-setup", (char *)url, NULL};
    if (proc_start(argv, PM_STDOUT, &p) < 0) return 0;
    Buf b = {0};
    int status;
    if (proc_collect(&p, &b, 40, &status) || status != 0) { free(b.d); return 0; }
    double len = 0;
    char *save = NULL;
    for (char *l = strtok_r((char *)buf_str(&b), "\n", &save); l; l = strtok_r(NULL, "\n", &save))
        if (!strncasecmp(l, "content-length:", 15)) len = atof(l + 15);
    free(b.d);
    return len;
}

static int fetch(const char *url, const char *path, double *size_out, char *errbuf, size_t errsz) {
    double total = probe_length(url);
    Proc p;
    char *argv_curl[] = {"curl", "-fsSL", "--connect-timeout", "30", "-A", "v4linux-setup", "-o", (char *)path, (char *)url, NULL};
    char *argv_wget[] = {"wget", "-q", "--timeout=30", "--tries=1", "-U", "v4linux-setup", "-O", (char *)path, (char *)url, NULL};
    char **argv = which("curl") ? argv_curl : which("wget") ? argv_wget : NULL;
    if (!argv) return fail("neither libcurl, curl nor wget is available; one of them is needed to download");
    if (proc_start(argv, PM_STDERR, &p) < 0) return fail("cannot run %s: %s", argv[0], strerror(errno));

    DlProg prog;
    dl_start(&prog);
    Buf err = {0};
    bool open_ = true;
    int rc = E_OK;
    while (open_) {
        struct pollfd pfd = {p.fd, POLLIN, 0};
        poll(&pfd, 1, 50);
        open_ = proc_drain(&p, &err);
        if ((rc = tick())) { proc_kill(&p); free(err.d); return rc; }
        struct stat st;
        double done = stat(path, &st) == 0 ? (double)st.st_size : 0;
        dl_progress(&prog, done, total);
    }
    int status = proc_wait(&p);
    if (status != 0) {
        char *msg = last_line(buf_str(&err));
        snprintf(errbuf, errsz, "%s", msg[0] ? msg : "download command failed");
        free(msg); free(err.d);
        return E_FAIL;
    }
    free(err.d);
    return check_downloaded(path, total, &prog, size_out, errbuf, errsz);
}

#define DOWNLOAD_BACKEND "external curl/wget (libcurl was not found at build time)"

#endif

static int s_download(Out *o) {
    m_log("download backend: %s", DOWNLOAD_BACKEND);
    const char *urls[2];
    int nurls = 0;
    urls[nurls++] = I.plan.url;
    if (I.plan.mirror_url) urls[nurls++] = I.plan.mirror_url;

    if (I.dry) {
        for (int i = 0; i < nurls; i++) m_log("would download %s%s", urls[i], i ? " (mirror fallback)" : "");
        strcpy(o->note, "dry run");
        return E_OK;
    }
    const char *tmpdir = getenv("TMPDIR");
    I.archive = xasprintf("%s/v4_dl.XXXXXX.tar.xz", tmpdir && *tmpdir ? tmpdir : "/tmp");
    int fd = mkstemps(I.archive, 7);
    if (fd < 0) return fail("cannot create a temporary file: %s", strerror(errno));
    close(fd);
    sl_push(&I.temp, xstrdup(I.archive));

    char last[512] = "";
    for (int u = 0; u < nurls; u++) {
        bool is_last = u == nurls - 1;
        int max_attempts = is_last ? 3 : 2;
        if (u > 0) {
            m_log("primary source unavailable; trying mirror: %s", urls[u]);
            m_update(-1, "trying mirror");
        }
        for (int attempt = 1; attempt <= max_attempts; attempt++) {
            double size = 0;
            char err[512] = "";
            int rc = fetch(urls[u], I.archive, &size, err, sizeof err);
            if (rc == E_OK) {
                char hb[32];
                human_bytes(size, hb, sizeof hb);
                snprintf(o->note, sizeof o->note, "%s%s", hb, u ? ", from mirror" : "");
                return E_OK;
            }
            if (rc == E_CANCEL) return rc;
            if (!err[0]) return rc;
            snprintf(last, sizeof last, "%s", err);
            m_log("download attempt %d from %s failed: %s", attempt, urls[u], err);
            if (attempt < max_attempts) {
                m_update(-1, "retrying in %ds (%s)", 1 << attempt, err);
                for (int i = 0; i < (1 << attempt) * 10; i++) { TRY(tick()); sleep_ms(100); }
            }
        }
    }
    return fail("download failed from %d source%s: %s", nurls, nurls == 1 ? "" : "s", last);
}
