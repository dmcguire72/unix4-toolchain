static int s_root(Out *o) {
    if (I.dry) {
        m_log("would copy %s -> %s", I.v4_source ? I.v4_source : "(downloaded root)", V4_DEST);
        strcpy(o->note, "dry run");
        return E_OK;
    }
    char *dst = D(V4_DEST);
    if (mkdir_p(dst, 0755) < 0) { int r = fail("cannot create %s: %s", dst, strerror(errno)); free(dst); return r; }
    char *rs = path_realpath(I.v4_source), *rd = path_realpath(dst);
    int rc = E_OK;
    if (!strcmp(rs, rd)) {
        strcpy(o->note, "already in place");
    } else {
        rc = not_nested(rs, rd, "Unix v4 root");
        int n = 0;
        if (!rc) rc = copy_tree(I.v4_source, dst, true, &n);
        if (!rc) snprintf(o->note, sizeof o->note, "%d files", n);
    }
    free(rs); free(rd); free(dst);
    return rc;
}

static int s_bin(Out *o) {
    if (I.dry) {
        m_log("would copy %s -> %s, install dispatcher and symlinks", I.bin_src, PDP11_DEST);
        strcpy(o->note, "dry run");
        return E_OK;
    }
    char *dst = D(PDP11_DEST);
    int rc = E_OK;
    if (mkdir_p(dst, 0755) < 0) { rc = fail("cannot create %s: %s", dst, strerror(errno)); goto out; }
    m_update(-1, "copying binaries");
    char *rd = path_realpath(dst);
    if (strcmp(I.bin_src, rd)) {
        rc = not_nested(I.bin_src, rd, "v4linux bin");
        if (!rc) rc = copy_tree(I.bin_src, dst, false, NULL);
    }
    free(rd);
    if (rc) goto out;
    char *emu = path_join(dst, "v4linux");
    bool exec_ok = access(emu, X_OK) == 0;
    free(emu);
    if (!exec_ok) { rc = fail("installed emulator is not executable: " PDP11_DEST "/v4linux"); goto out; }

    char *src, *dest;
    src = path_join(I.bin_src, "v4linux-dispatch"); dest = D(DISPATCH_DEST);
    rc = install_file(src, dest, 0755); free(src); free(dest);
    if (rc) goto out;
    dest = path_join(dst, "uninstall-script");
    rc = install_file(I.uninstall_script, dest, 0755); free(dest);
    if (rc) goto out;
    dest = path_join(dst, "uninstall");
    rc = install_file(I.uninstall_boot, dest, 0755); free(dest);
    if (rc) goto out;
    dest = D("/usr/bin/v4-uninstall");
    rc = make_symlink(PDP11_DEST "/uninstall", dest); free(dest);
    for (int i = 0; i < NTOOLS && !rc; i++) {
        char *ln = link_name(REQUIRED_TOOLS[i]), *rel = xasprintf("/usr/bin/%s", ln), *lp = D(rel), *tg = xasprintf(PDP11_DEST "/%s", REQUIRED_TOOLS[i]);
        rc = make_symlink(tg, lp);
        free(ln); free(rel); free(lp); free(tg);
    }
    if (!rc) snprintf(o->note, sizeof o->note, "%d commands linked", NTOOLS);
out:
    free(dst);
    return rc;
}

#ifdef V4_HAVE_ZLIB

static int gzip_file(const char *path, Buf *out) {
    size_t len;
    char *data = read_file(path, &len);
    if (!data) return fail("cannot read %s: %s", path, strerror(errno));
    z_stream zs;
    memset(&zs, 0, sizeof zs);
    if (deflateInit2(&zs, Z_BEST_COMPRESSION, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        free(data);
        return fail("cannot initialise zlib");
    }
    uLong bound = deflateBound(&zs, (uLong)len) + 32;
    unsigned char *dst = xmalloc(bound);
    zs.next_in = (Bytef *)data;
    zs.avail_in = (uInt)len;
    zs.next_out = dst;
    zs.avail_out = (uInt)bound;
    int r = deflate(&zs, Z_FINISH);
    if (r == Z_STREAM_END) buf_add(out, (const char *)dst, zs.total_out);
    deflateEnd(&zs);
    free(dst);
    free(data);
    return r == Z_STREAM_END ? E_OK : fail("zlib failed to compress %s", path);
}

#define GZIP_BACKEND "zlib"

#else

static int gzip_file(const char *path, Buf *out) {
    Proc p;
    char *argv[] = {"gzip", "-9nc", (char *)path, NULL};
    if (proc_start(argv, PM_STDOUT, &p) < 0) return fail("required command not found: gzip");
    int status;
    int rc = proc_collect(&p, out, 0, &status);
    if (rc) return rc;
    if (status != 0) return fail("gzip failed on %s (exit %d)", path, status);
    return E_OK;
}

#define GZIP_BACKEND "external gzip (zlib was not found at build time)"

#endif

static int s_man(Out *o) {
    m_log("gzip backend: %s", GZIP_BACKEND);
    if (I.dry) {
        m_log("would install %zu man pages", I.nman);
        strcpy(o->note, "dry run");
        return E_OK;
    }
    char *dest_root = D(MAN_DEST), *link_root = D(MAN_LINK_ROOT), *manifest = D(MAN_MANIFEST);
    int rc = E_OK;
    FILE *mf = NULL;
    if (mkdir_p(dest_root, 0755) < 0 || mkdir_p(link_root, 0755) < 0) { rc = fail("cannot create man directories: %s", strerror(errno)); goto out; }
    if (islink(manifest)) { rc = fail("refusing symlinked installation manifest: %s", manifest); goto out; }
    if (lexists(manifest) && !isfile(manifest)) { rc = fail("man installation manifest is not a regular file: %s", manifest); goto out; }

    if (isfile(manifest)) {
        size_t len;
        char *data = read_file(manifest, &len);
        if (!data) { rc = fail("cannot read %s: %s", manifest, strerror(errno)); goto out; }
        for (size_t pos = 0; pos < len;) {
            size_t n = strnlen(data + pos, len - pos);
            if (n) {
                char *rel = strndup(data + pos, n);
                if (!valid_man_rel(rel)) { rc = fail("invalid path in %s", manifest); free(rel); free(data); goto out; }
                char *link = path_join(link_root, rel), *want = xasprintf(MAN_DEST "/%s", rel);
                char target[PATH_MAX];
                ssize_t t = islink(link) ? readlink(link, target, sizeof target - 1) : -1;
                if (t >= 0) { target[t] = 0; if (!strcmp(target, want)) unlink(link); }
                free(link); free(want); free(rel);
            }
            pos += n + 1;
        }
        free(data);
    }

    mf = fopen(manifest, "wb");
    if (!mf) { rc = fail("cannot write %s: %s", manifest, strerror(errno)); goto out; }
    chmod(manifest, 0644);
    for (size_t i = 0; i < I.nman && !rc; i++) {
        if ((rc = tick())) break;
        const char *page = I.man_pages[i].page, *rel = I.man_pages[i].rel;
        char *section = strndup(rel, (size_t)(strchr(rel, '/') - rel));
        char *dest_dir = path_join(dest_root, section), *link_dir = path_join(link_root, section);
        if (mkdir_p(dest_dir, 0755) < 0 || mkdir_p(link_dir, 0755) < 0) rc = fail("cannot create man section directory %s: %s", section, strerror(errno));
        free(section); free(dest_dir); free(link_dir);
        if (rc) break;

        char *dest_file = path_join(dest_root, rel);
        size_t pl = strlen(page);
        if (pl >= 3 && !strcmp(page + pl - 3, ".gz")) {
            size_t len;
            char *data = read_file(page, &len);
            if (!data) rc = fail("cannot read %s: %s", page, strerror(errno));
            else { rc = write_file(dest_file, data, len, 0644); free(data); }
        } else {
            Buf gz = {0};
            rc = gzip_file(page, &gz);
            if (!rc) rc = write_file(dest_file, buf_str(&gz), gz.n, 0644);
            free(gz.d);
        }
        free(dest_file);
        if (rc) break;

        char *link = path_join(link_root, rel), *target = xasprintf(MAN_DEST "/%s", rel);
        if (islink(link)) {
            char cur[PATH_MAX];
            ssize_t n = readlink(link, cur, sizeof cur - 1);
            cur[n < 0 ? 0 : n] = 0;
            if (strcmp(cur, target)) rc = fail("man page link exists with a different target: %s", link);
        } else if (lexists(link)) {
            rc = fail("refusing to replace existing non-symlink man page: %s", link);
        } else if (symlink(target, link) < 0) {
            rc = fail("cannot create symlink %s: %s", link, strerror(errno));
        }
        free(link); free(target);
        if (rc) break;
        fwrite(rel, 1, strlen(rel) + 1, mf);
        m_update((double)(i + 1) / (double)I.nman, "%zu/%zu pages", i + 1, I.nman);
    }
    if (!rc) {
        I.man_count = (int)I.nman;
        snprintf(o->note, sizeof o->note, "%zu pages", I.nman);
    }
out:
    if (mf) fclose(mf);
    free(dest_root); free(link_root); free(manifest);
    return rc;
}
