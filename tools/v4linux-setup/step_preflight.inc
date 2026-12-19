static int not_nested(const char *src, const char *dst, const char *label) {
    if (!strcmp(src, dst)) return E_OK;
    char *s = xasprintf("%s/", src), *d = xasprintf("%s/", dst);
    int rc = E_OK;
    if (starts_with(s, d)) rc = fail("%s source is inside the destination: %s", label, src);
    else if (starts_with(d, s)) rc = fail("%s destination is inside the source: %s", label, dst);
    free(s); free(d);
    return rc;
}

static int need_root(void) {
    if (I.activating && !I.is_root) return fail("this installer must run as root. Try: sudo ./build install");
    return E_OK;
}

static int check_v4_root(const char *path, char **root_out) {
    if (!isdir(path)) return fail("Unix v4 root is not a directory: %s", path);
    char *root = xstrdup(path);
    char *bindir = path_join(path, "bin");
    if (!isdir(bindir)) {
        DIR *d = opendir(path);
        SL names = {0};
        struct dirent *e;
        while (d && (e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sl_push(&names, xstrdup(e->d_name));
        if (d) closedir(d);
        qsort(names.v, names.n, sizeof *names.v, cmp_str);
        for (size_t i = 0; i < names.n; i++) {
            char *cand = path_join(path, names.v[i]), *cb = path_join(cand, "bin");
            bool hit = isdir(cb);
            free(cb);
            if (hit) { free(root); root = cand; break; }
            free(cand);
        }
        sl_free(&names);
    }
    free(bindir);
    bindir = path_join(root, "bin");
    bool ok = isdir(bindir);
    free(bindir);
    if (!ok) { int r = fail("%s does not look like a Unix v4 root (no bin/ directory)", path); free(root); return r; }
    *root_out = root;
    return E_OK;
}

static int collect_man_pages(void) {
    SL secs = {0};
    DIR *d = isdir(I.man_src) ? opendir(I.man_src) : NULL;
    struct dirent *e;
    while (d && (e = readdir(d)))
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sl_push(&secs, xstrdup(e->d_name));
    if (d) closedir(d);
    qsort(secs.v, secs.n, sizeof *secs.v, cmp_str);

    SL seen = {0};
    size_t cap = 0;
    int rc = E_OK;
    for (size_t i = 0; i < secs.n && !rc; i++) {
        const char *section = secs.v[i];
        char *sdir = path_join(I.man_src, section);
        if (!starts_with(section, "man") || (!isdir(sdir) && !islink(sdir))) { free(sdir); continue; }
        if (islink(sdir)) { rc = fail("refusing symlinked man source directory: %s", sdir); free(sdir); break; }
        SL names = {0};
        DIR *sd = opendir(sdir);
        while (sd && (e = readdir(sd)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sl_push(&names, xstrdup(e->d_name));
        if (sd) closedir(sd);
        qsort(names.v, names.n, sizeof *names.v, cmp_str);
        for (size_t k = 0; k < names.n && !rc; k++) {
            char *page = path_join(sdir, names.v[k]);
            if (!isfile(page)) { free(page); continue; }
            size_t nl = strlen(names.v[k]);
            char *rel = (nl >= 3 && !strcmp(names.v[k] + nl - 3, ".gz")) ? xasprintf("%s/%s", section, names.v[k])
                                                                          : xasprintf("%s/%s.gz", section, names.v[k]);
            if (!valid_man_rel(rel)) rc = fail("invalid man page path: %s", rel);
            else {
                bool dup = false;
                for (size_t s = 0; s < seen.n; s++) if (!strcmp(seen.v[s], rel)) { dup = true; break; }
                if (dup) rc = fail("multiple source man pages map to %s", rel);
            }
            if (rc) { free(page); free(rel); break; }
            sl_push(&seen, xstrdup(rel));
            if (I.nman == cap) { cap = cap ? cap * 2 : 32; I.man_pages = xrealloc(I.man_pages, cap * sizeof *I.man_pages); }
            I.man_pages[I.nman++] = (ManPage){page, rel};
        }
        sl_free(&names);
        free(sdir);
    }
    sl_free(&secs);
    sl_free(&seen);
    if (!rc && !I.nman) rc = fail("no man pages found under %s/man*/*", I.man_src);
    return rc;
}

static int s_preflight(Out *o) {
    (void)o;
    TRY(need_root());
    I.bin_src = path_realpath(I.plan.bin_dir);
    if (!isdir(I.bin_src)) return fail("bin directory not found: %s (run './build' first)", I.plan.bin_dir);
    static const char *const exes[] = {"v4linux", "v4linux-dispatch"};
    for (int i = 0; i < 2; i++) {
        char *p = path_join(I.bin_src, exes[i]);
        bool ok = isfile(p) && access(p, X_OK) == 0;
        if (!ok) { int r = fail("expected executable %s (run './build' first)", p); free(p); return r; }
        free(p);
    }
    Buf missing = {0};
    for (int i = 0; i < NTOOLS; i++) {
        char *p = path_join(I.bin_src, REQUIRED_TOOLS[i]);
        if (!isfile(p)) {
            if (missing.n) buf_add(&missing, ", ", 2);
            buf_add(&missing, REQUIRED_TOOLS[i], strlen(REQUIRED_TOOLS[i]));
        }
        free(p);
    }
    if (missing.n) { int r = fail("missing from %s: %s (run './build' first)", I.bin_src, buf_str(&missing)); free(missing.d); return r; }
    free(missing.d);

    char *dumpdir = path_join(I.here, "dumpinfo");
    I.magic_src = path_join(dumpdir, "v4dump.magic");
    free(dumpdir);
    struct stat st;
    if (lstat(I.magic_src, &st) < 0 || !S_ISREG(st.st_mode))
        return fail("expected regular magic definition file: %s", I.magic_src);
    I.uninstall_script = path_join(I.here, "v4linux-uninstall.sh");
    I.uninstall_boot = path_join(I.here, "v4linux-uninstall-boot.sh");
    if (!isfile(I.uninstall_script)) return fail("cannot find %s", I.uninstall_script);
    if (!isfile(I.uninstall_boot)) return fail("cannot find %s", I.uninstall_boot);

    char *parent = path_dirname(I.bin_src), *usr = path_join(parent, "usr");
    I.man_src = path_join(usr, "man");
    free(parent); free(usr);
    TRY(collect_man_pages());

    if (I.plan.local_root) {
        TRY(check_v4_root(I.plan.local_root, &I.v4_source));
        m_log("Unix v4 root: %s", I.v4_source);
    }

    if (I.activating) {
        if (!which("mount") || !which("umount")) return fail("'mount' and 'umount' (util-linux) are required");
        if (!I.plan.replace_active && (is_mountpoint(GUEST_ROOT) || is_mountpoint(HOST_STAGING)))
            return fail(GUEST_ROOT " is already mounted; run 'sudo v4-uninstall' first.");
        if (!fs_supported("overlay")) {
            TRY(sh(false, 0, NULL, NULL, "modprobe", "overlay", NULL));
            if (!fs_supported("overlay")) return fail("the kernel has no OverlayFS support (modprobe overlay failed)");
        }
        if (!isdir(BINFMT_DIR) && !is_mountpoint(BINFMT_DIR)) {
            TRY(sh(false, 0, NULL, NULL, "modprobe", "binfmt_misc", NULL));
            if (!fs_supported("binfmt_misc")) return fail("the kernel has no binfmt_misc support");
        }
        I.systemd = isdir("/run/systemd/system") && which("systemctl");
        if (!I.systemd) m_warn("systemd not detected: the guest mounts will not survive a reboot");
    }
    return E_OK;
}

static int deactivate(void) {
    if (I.destdir[0] || I.dry) return E_OK;
    if (exists(SERVICE_FILE) && which("systemctl"))
        TRY(sh(false, 0, NULL, NULL, "systemctl", "disable", "--now", SERVICE_NAME, NULL));
    static const struct { const char *mp; bool recursive; } mounts[] = {
        {HOST_MOUNT, true}, {HOME_MOUNT, true}, {TMP_MOUNT, true}, {GUEST_ROOT, false}, {HOST_STAGING, true}};
    for (size_t i = 0; i < sizeof mounts / sizeof *mounts; i++) {
        if (!is_mountpoint(mounts[i].mp)) continue;
        if (mounts[i].recursive) TRY(sh(false, 0, NULL, NULL, "umount", "-R", mounts[i].mp, NULL));
        else TRY(sh(false, 0, NULL, NULL, "umount", mounts[i].mp, NULL));
    }
    for (size_t i = 0; i < sizeof BINFMT_NAMES / sizeof *BINFMT_NAMES; i++) {
        char *entry = path_join(BINFMT_DIR, BINFMT_NAMES[i]);
        if (exists(entry)) {
            FILE *f = fopen(entry, "w");
            if (f) { fputs("-1\n", f); fclose(f); }
        }
        free(entry);
    }
    if (isdir(HOST_STAGING)) rmdir(HOST_STAGING);
    return E_OK;
}

static int s_stop_old(Out *o) {
    if (I.dry) { strcpy(o->note, "dry run"); return E_OK; }
    TRY(deactivate());
    if (is_mountpoint(GUEST_ROOT))
        return fail("could not unmount " GUEST_ROOT "; close any shells or programs using it and try again.");
    strcpy(o->note, "stopped");
    return E_OK;
}
