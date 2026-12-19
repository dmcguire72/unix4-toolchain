static int s_magic(Out *o) {
    if (I.dry) {
        m_log("would add managed block to %s", MAGIC_DEST);
        strcpy(o->note, "dry run");
        return E_OK;
    }
    char *dst = D(MAGIC_DEST);
    int rc = E_OK;
    SL kept = {0};
    char *block = NULL, *text = NULL;
    uid_t uid = 0;
    gid_t gid = 0;
    mode_t mode = 0644;
    if (islink(dst)) { rc = fail("refusing symlinked magic database: %s", dst); goto out; }
    if (lexists(dst) && !isfile(dst)) { rc = fail("magic database is not a regular file: %s", dst); goto out; }
    if (exists(dst)) {
        struct stat st;
        stat(dst, &st);
        uid = st.st_uid; gid = st.st_gid; mode = st.st_mode & 07777;
        FILE *f = fopen(dst, "rb");
        if (!f) { rc = fail("cannot read %s: %s", dst, strerror(errno)); goto out; }
        bool inside = false, found_begin = false, found_end = false, bad = false;
        char *line = NULL;
        size_t cap = 0;
        ssize_t n;
        while ((n = getline(&line, &cap, f)) > 0) {
            char *bare = xstrdup(line);
            size_t bl = strlen(bare);
            while (bl && (bare[bl - 1] == '\n' || bare[bl - 1] == '\r')) bare[--bl] = 0;
            if (!strcmp(bare, MAGIC_BEGIN)) { bad |= inside || found_begin; inside = found_begin = true; }
            else if (!strcmp(bare, MAGIC_END)) { bad |= !inside || found_end; inside = false; found_end = true; }
            else if (!inside) sl_push(&kept, xstrdup(line));
            free(bare);
        }
        free(line);
        fclose(f);
        if (inside || found_begin != found_end || bad) { rc = fail("malformed v4linux magic block in %s; refusing to modify it", dst); goto out; }
    }
    while (kept.n) {
        const char *l = kept.v[kept.n - 1];
        bool blank = true;
        for (; *l; l++) if (!isspace((unsigned char)*l)) blank = false;
        if (!blank) break;
        free(kept.v[--kept.n]);
    }
    Buf base = {0};
    for (size_t i = 0; i < kept.n; i++) buf_add(&base, kept.v[i], strlen(kept.v[i]));
    if (base.n && base.d[base.n - 1] != '\n') buf_add(&base, "\n", 1);
    size_t blen;
    block = read_file(I.magic_src, &blen);
    if (!block) { free(base.d); rc = fail("cannot read %s: %s", I.magic_src, strerror(errno)); goto out; }
    Buf all = {0};
    if (base.n) { buf_add(&all, base.d, base.n); buf_add(&all, "\n", 1); }
    buf_add(&all, MAGIC_BEGIN "\n", sizeof MAGIC_BEGIN);
    buf_add(&all, block, blen);
    buf_add(&all, "\n" MAGIC_END "\n", sizeof MAGIC_END + 1);
    free(base.d);

    char *dir = path_dirname(dst);
    if (mkdir_p(dir, 0777) < 0) { rc = fail("cannot create %s: %s", dir, strerror(errno)); free(dir); free(all.d); goto out; }
    char *tmp = xasprintf("%s/.magic.v4linux.XXXXXX", dir);
    free(dir);
    int fd = mkstemp(tmp);
    if (fd < 0) { rc = fail("cannot create temporary file for %s: %s", dst, strerror(errno)); free(tmp); free(all.d); goto out; }
    int err = 0;
    for (size_t off = 0; off < all.n && !err;) {
        ssize_t w = write(fd, all.d + off, all.n - off);
        if (w < 0) { if (errno != EINTR) err = errno; } else off += (size_t)w;
    }
    if (close(fd) < 0 && !err) err = errno;
    if (!err && I.is_root && chown(tmp, uid, gid) < 0) err = errno;
    if (!err && chmod(tmp, mode) < 0) err = errno;
    if (!err && rename(tmp, dst) < 0) err = errno;
    if (err) { unlink(tmp); rc = fail("cannot update %s: %s", dst, strerror(err)); }
    else strcpy(o->note, "updated");
    free(tmp); free(all.d);
out:
    sl_free(&kept);
    free(block); free(text); free(dst);
    return rc;
}

static int s_service(Out *o) {
    if (I.dry) {
        m_log("would write runtime script and systemd unit");
        strcpy(o->note, "dry run");
        return E_OK;
    }
    char *script = fill(RUNTIME_TEMPLATE), *unit = fill(SERVICE_TEMPLATE);
    char *sp = D(RUNTIME_SCRIPT), *up = D(SERVICE_FILE);
    int rc = write_file(sp, script, strlen(script), 0755);
    if (!rc) rc = write_file(up, unit, strlen(unit), 0644);
    free(script); free(unit); free(sp); free(up);
    if (!rc) strcpy(o->note, "runtime script + unit");
    return rc;
}

static int s_activate(Out *o) {
    I.undo_deactivate = true;
    if (I.systemd) {
        m_update(-1, "systemd");
        TRY(sh(true, 0, NULL, NULL, "systemctl", "daemon-reload", NULL));
        int rc = 0;
        TRY(sh(false, 0, &rc, NULL, "systemctl", "enable", "--now", SERVICE_NAME, NULL));
        if (rc != 0) {
            char *journal = NULL;
            TRY(sh(false, 0, NULL, &journal, "journalctl", "-u", SERVICE_NAME, "-n", "15", "--no-pager", NULL));
            char *tail = journal[0] ? last_line(journal) : xstrdup("see 'journalctl -u v4linux'");
            int r = fail("%s failed to start: %s", SERVICE_NAME, tail);
            free(tail); free(journal);
            return r;
        }
        strcpy(o->note, "service enabled and started");
        return E_OK;
    }
    char *script = D(RUNTIME_SCRIPT);
    int rc = sh(true, 0, NULL, NULL, script, NULL);
    free(script);
    if (!rc) strcpy(o->note, "mounted (no systemd)");
    return rc;
}

static int s_verify(Out *o) {
    SL problems = {0};
    for (int i = 0; i < NTOOLS; i++) {
        char *ln = link_name(REQUIRED_TOOLS[i]), *link = xasprintf("/usr/bin/%s", ln);
        if (access(link, X_OK) != 0) sl_push(&problems, xasprintf("%s is not executable", link));
        free(ln); free(link);
    }
    const char *mps[] = {GUEST_ROOT, HOST_MOUNT, HOME_MOUNT, TMP_MOUNT};
    for (int i = 0; i < 4; i++)
        if (!is_mountpoint(mps[i])) sl_push(&problems, xasprintf("%s is not mounted", mps[i]));
    for (size_t i = 0; i < sizeof BINFMT_NAMES / sizeof *BINFMT_NAMES; i++) {
        char *entry = path_join(BINFMT_DIR, BINFMT_NAMES[i]);
        FILE *f = fopen(entry, "r");
        if (!f) sl_push(&problems, xasprintf("binfmt handler %s is not registered", BINFMT_NAMES[i]));
        else {
            char first[16] = "";
            if (!fgets(first, sizeof first, f)) first[0] = 0;
            if (!starts_with(first, "enabled")) sl_push(&problems, xasprintf("binfmt handler %s is disabled", BINFMT_NAMES[i]));
            fclose(f);
        }
        free(entry);
    }
    if (!problems.n) {
        m_update(-1, "running a guest program");
        int rc = 0;
        char *out = NULL;
        int r = sh(false, 15, &rc, &out, GUEST_ROOT "/bin/echo", "v4-ok", NULL);
        if (r == E_CANCEL) { sl_free(&problems); return r; }
        if (r) sl_push(&problems, xasprintf("smoke test could not run: %s", g_err));
        else if (!strstr(out, "v4-ok")) sl_push(&problems, xasprintf("smoke test failed: " GUEST_ROOT "/bin/echo v4-ok exited %d", rc));
        free(out);
    }
    if (problems.n) {
        for (size_t i = 0; i < problems.n; i++) m_warn("%s", problems.v[i]);
        o->status = WARN;
        snprintf(o->note, sizeof o->note, "%zu problem(s)", problems.n);
    } else {
        strcpy(o->note, "all checks passed");
    }
    sl_free(&problems);
    return E_OK;
}
