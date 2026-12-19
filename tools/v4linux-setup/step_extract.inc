static int check_member(const char *name, const char *kind, const char *link) {
    if (name[0] == '/') return fail("unsafe path in archive: %s", name);
    char *copy = xstrdup(name), *save = NULL;
    for (char *t = strtok_r(copy, "/", &save); t; t = strtok_r(NULL, "/", &save))
        if (!strcmp(t, "..")) { free(copy); return fail("unsafe path in archive: %s", name); }
    free(copy);
    if (link) {
        char *base = (kind[0] == 'l') ? path_dirname(name) : xstrdup("");
        char *joined = path_join(base, link), *res = path_normpath(joined);
        bool bad = link[0] == '/' || !strcmp(res, "..") || starts_with(res, "../");
        free(base); free(joined); free(res);
        if (bad) return fail("unsafe link in archive: %s -> %s", name, link);
    }
    return E_OK;
}

static int tar_list(const char *archive, bool verbose, SL *lines) {
    char *argv_v[] = {"tar", "-tvf", (char *)archive, NULL};
    char *argv_n[] = {"tar", "-tf", (char *)archive, NULL};
    char **argv = verbose ? argv_v : argv_n;
    Proc p;
    if (proc_start(argv, PM_STDOUT, &p) < 0)
        return fail("required command not found: tar (%s)", strerror(errno));
    Buf b = {0};
    int status;
    int rc = proc_collect(&p, &b, 0, &status);
    if (rc) { free(b.d); return rc; }
    if (status != 0) {
        free(b.d);
        Buf e = {0};
        if (proc_start(argv, PM_STDERR, &p) == 0) proc_collect(&p, &e, 0, &status);
        char *msg = last_line(buf_str(&e));
        rc = fail("cannot read the downloaded archive: %s", msg[0] ? msg : "tar failed");
        free(msg); free(e.d);
        return rc;
    }
    char *save = NULL;
    for (char *l = strtok_r((char *)buf_str(&b), "\n", &save); l; l = strtok_r(NULL, "\n", &save)) sl_push(lines, xstrdup(l));
    free(b.d);
    return E_OK;
}

static int check_links(const char *root, const char *rel) {
    char *dir = *rel ? path_join(root, rel) : xstrdup(root);
    DIR *d = opendir(dir);
    free(dir);
    if (!d) return E_OK;
    struct dirent *e;
    int rc = E_OK;
    SL subdirs = {0};
    while ((e = readdir(d)) && !rc) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char *r = *rel ? path_join(rel, e->d_name) : xstrdup(e->d_name);
        char *full = path_join(root, r);
        struct stat st;
        if (lstat(full, &st) == 0) {
            if (S_ISLNK(st.st_mode)) {
                char target[PATH_MAX];
                ssize_t n = readlink(full, target, sizeof target - 1);
                if (n >= 0) { target[n] = 0; rc = check_member(r, "l", target); }
            } else if (S_ISDIR(st.st_mode)) {
                sl_push(&subdirs, xstrdup(r));
            }
        }
        free(r); free(full);
    }
    closedir(d);
    for (size_t i = 0; i < subdirs.n && !rc; i++) rc = check_links(root, subdirs.v[i]);
    sl_free(&subdirs);
    return rc;
}

static int extract_exec(const char *archive, const char *target, size_t *count_out) {
    SL names = {0}, verbose = {0};
    int rc = tar_list(archive, false, &names);
    for (size_t i = 0; !rc && i < names.n; i++) rc = check_member(names.v[i], "", NULL);
    if (!rc) rc = tar_list(archive, true, &verbose);
    for (size_t i = 0; !rc && i < verbose.n; i++) {
        const char *l = verbose.v[i];
        if (l[0] != 'l' && l[0] != 'h') continue;
        const char *p = l;
        for (int f = 0; f < 5 && *p; f++) { while (*p == ' ') p++; while (*p && *p != ' ') p++; }
        while (*p == ' ') p++;
        const char *sep = l[0] == 'l' ? strstr(p, " -> ") : strstr(p, " link to ");
        if (!sep) continue;
        char *name = strndup(p, (size_t)(sep - p));
        const char *link = sep + (l[0] == 'l' ? 4 : 9);
        rc = check_member(name, l[0] == 'l' ? "l" : "h", link);
        free(name);
    }
    size_t total = names.n;
    sl_free(&names);
    sl_free(&verbose);
    if (rc) return rc;

    Proc p;
    char *argv[] = {"tar", "-xpvf", (char *)archive, "-C", (char *)target, NULL};
    if (proc_start(argv, PM_BOTH, &p) < 0) return fail("required command not found: tar (%s)", strerror(errno));
    Buf pending = {0};
    char lasterr[512] = "";
    size_t count = 0;
    bool open_ = true;
    while (open_) {
        struct pollfd pfd = {p.fd, POLLIN, 0};
        poll(&pfd, 1, 100);
        open_ = proc_drain(&p, &pending);
        if ((rc = tick())) { proc_kill(&p); free(pending.d); return rc; }
        char *start = pending.d ? pending.d : (char *)"", *nl;
        size_t consumed = 0;
        while ((nl = memchr(start + consumed, '\n', pending.n - consumed))) {
            *nl = 0;
            const char *name = start + consumed;
            if (*name) {
                count++;
                snprintf(lasterr, sizeof lasterr, "%s", name);
                double f = total ? (double)count / (double)total : -1;
                m_update(f > 1 ? 1.0 : f, "%zu entries  %.40s", count, name);
            }
            consumed += (size_t)(nl - name) + 1;
        }
        if (consumed) {
            memmove(pending.d, pending.d + consumed, pending.n - consumed);
            pending.n -= consumed;
            pending.d[pending.n] = 0;
        }
    }
    free(pending.d);
    int status = proc_wait(&p);
    if (status != 0) return fail("extraction failed: %s", lasterr[0] ? lasterr : "tar exited with an error");
    TRY(check_links(target, ""));
    *count_out = count;
    return E_OK;
}

#ifdef V4_HAVE_LIBARCHIVE

static int extract_libarchive(const char *archive, const char *target, size_t *count_out, bool *unreadable) {
    *unreadable = false;
    struct stat st;
    double size = (stat(archive, &st) == 0 && st.st_size > 0) ? (double)st.st_size : 1;
    struct archive *a = archive_read_new();
    archive_read_support_filter_all(a);
    archive_read_support_format_tar(a);
    if (archive_read_open_filename(a, archive, 1 << 16) != ARCHIVE_OK) {
        *unreadable = true;
        fail("cannot read the downloaded archive: %s", archive_error_string(a));
        archive_read_free(a);
        return E_FAIL;
    }
    struct archive *w = archive_write_disk_new();
    int flags = ARCHIVE_EXTRACT_PERM | ARCHIVE_EXTRACT_TIME | ARCHIVE_EXTRACT_SECURE_NODOTDOT;
    if (I.is_root) flags |= ARCHIVE_EXTRACT_OWNER;
    archive_write_disk_set_options(w, flags);
    archive_write_disk_set_standard_lookup(w);

    int rc = E_OK;
    size_t count = 0;
    for (;;) {
        if ((rc = tick())) break;
        struct archive_entry *e;
        int r = archive_read_next_header(a, &e);
        if (r == ARCHIVE_EOF) break;
        if (r < ARCHIVE_WARN) {
            if (count == 0) *unreadable = true;
            rc = fail("cannot read the downloaded archive: %s", archive_error_string(a));
            break;
        }
        const char *name = archive_entry_pathname(e), *sym = archive_entry_symlink(e), *hard = archive_entry_hardlink(e);
        if (!name) { rc = fail("unsafe path in archive: (unnamed entry)"); break; }
        char *nm = xstrdup(name);
        rc = check_member(nm, sym ? "l" : hard ? "h" : "", sym ? sym : hard);
        if (rc) { free(nm); break; }
        count++;
        double done = (double)archive_filter_bytes(a, -1) / size;
        m_update(done > 1 ? 1.0 : done, "%zu entries  %.40s", count, nm);

        char *full = path_join(target, nm);
        archive_entry_set_pathname(e, full);
        free(full);
        if (hard) {
            char *hl = path_join(target, hard);
            archive_entry_set_hardlink(e, hl);
            free(hl);
        }
        free(nm);

        r = archive_write_header(w, e);
        if (r < ARCHIVE_WARN) { rc = fail("extraction failed: %s", archive_error_string(w)); break; }
        if (archive_entry_size(e) > 0 || archive_entry_size_is_set(e) == 0) {
            const void *buf;
            size_t len;
            la_int64_t off;
            while ((r = archive_read_data_block(a, &buf, &len, &off)) == ARCHIVE_OK) {
                if ((rc = tick())) break;
                if (archive_write_data_block(w, buf, len, off) < ARCHIVE_WARN) {
                    rc = fail("extraction failed: %s", archive_error_string(w));
                    break;
                }
            }
            if (rc) break;
            if (r != ARCHIVE_EOF) { rc = fail("extraction failed: %s", archive_error_string(a)); break; }
        }
        if (archive_write_finish_entry(w) < ARCHIVE_WARN) { rc = fail("extraction failed: %s", archive_error_string(w)); break; }
    }
    archive_write_close(w);
    archive_write_free(w);
    archive_read_free(a);
    if (!rc) *count_out = count;
    return rc;
}

#define EXTRACT_BACKEND "libarchive"
#else
#define EXTRACT_BACKEND "external tar (libarchive was not found at build time)"
#endif

static int s_extract(Out *o) {
    if (I.dry) { strcpy(o->note, "dry run"); return E_OK; }
    char *target;
    if (I.plan.kind == KIND_CACHE) {
        target = xasprintf("%s.partial", I.plan.cache_dir);
        char *dir = path_dirname(target);
        if (mkdir_p(dir, 0777) < 0) { int r = fail("cannot create %s: %s", dir, strerror(errno)); free(dir); free(target); return r; }
        free(dir);
    } else {
        const char *tmpdir = getenv("TMPDIR");
        target = xasprintf("%s/v4_extracted.XXXXXX", tmpdir && *tmpdir ? tmpdir : "/tmp");
        if (!mkdtemp(target)) { int r = fail("cannot create a temporary directory: %s", strerror(errno)); free(target); return r; }
    }
    if (lexists(target)) rm_rf(target);
    if (mkdir_p(target, 0777) < 0) return fail("cannot create %s: %s", target, strerror(errno));
    sl_push(&I.temp, xstrdup(target));

    size_t count = 0;
    int rc;
    m_log("extract backend: %s", EXTRACT_BACKEND);
#ifdef V4_HAVE_LIBARCHIVE
    bool unreadable = false;
    rc = extract_libarchive(I.archive, target, &count, &unreadable);
    if (rc == E_FAIL && unreadable) {
        m_log("libarchive cannot read this archive (%s); trying tar", g_err);
        rm_rf(target);
        mkdir_p(target, 0777);
        rc = extract_exec(I.archive, target, &count);
    }
#else
    rc = extract_exec(I.archive, target, &count);
#endif
    if (rc) return rc;

    unlink(I.archive);
    for (size_t i = 0; i < I.temp.n; i++)
        if (!strcmp(I.temp.v[i], I.archive)) { free(I.temp.v[i]); memmove(&I.temp.v[i], &I.temp.v[i + 1], (I.temp.n - i - 1) * sizeof *I.temp.v); I.temp.n--; break; }

    char *final = target;
    if (I.plan.kind == KIND_CACHE) {
        if (lexists(I.plan.cache_dir)) rm_rf(I.plan.cache_dir);
        if (rename(target, I.plan.cache_dir) < 0) return fail("cannot move %s to %s: %s", target, I.plan.cache_dir, strerror(errno));
        for (size_t i = 0; i < I.temp.n; i++)
            if (!strcmp(I.temp.v[i], target)) { free(I.temp.v[i]); memmove(&I.temp.v[i], &I.temp.v[i + 1], (I.temp.n - i - 1) * sizeof *I.temp.v); I.temp.n--; break; }
        final = I.plan.cache_dir;
    }
    TRY(check_v4_root(final, &I.v4_source));
    m_log("Unix v4 root: %s", I.v4_source);
    snprintf(o->note, sizeof o->note, "%zu entries", count);
    return E_OK;
}
