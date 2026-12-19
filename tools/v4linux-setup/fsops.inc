static void chown_like(const char *path, const struct stat *st, bool follow) {
    if (!I.is_root) return;
    int rc = follow ? chown(path, st->st_uid, st->st_gid) : lchown(path, st->st_uid, st->st_gid);
    if (rc < 0) m_log("  chown %s: %s", path, strerror(errno));
}

static int write_file(const char *path, const char *data, size_t len, mode_t mode) {
    char *dir = path_dirname(path);
    if (mkdir_p(dir, 0777) < 0) { int r = fail("cannot create %s: %s", dir, strerror(errno)); free(dir); return r; }
    char *tmp = xasprintf("%s/.v4tmp.XXXXXX", dir);
    free(dir);
    int fd = mkstemp(tmp);
    if (fd < 0) { int r = fail("cannot create temporary file for %s: %s", path, strerror(errno)); free(tmp); return r; }
    size_t off = 0;
    int err = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) { if (errno == EINTR) continue; err = errno; break; }
        off += (size_t)n;
    }
    if (!err && close(fd) < 0) err = errno; else if (err) close(fd);
    if (!err && chmod(tmp, mode) < 0) err = errno;
    if (!err && rename(tmp, path) < 0) err = errno;
    if (err) { unlink(tmp); free(tmp); return fail("cannot write %s: %s", path, strerror(err)); }
    free(tmp);
    return E_OK;
}

static int install_file(const char *src, const char *dst, mode_t mode) {
    size_t len;
    char *data = read_file(src, &len);
    if (!data) return fail("cannot read %s: %s", src, strerror(errno));
    int rc = write_file(dst, data, len, mode);
    free(data);
    return rc;
}

static int make_symlink(const char *target, const char *link) {
    char *dir = path_dirname(link);
    int rc = mkdir_p(dir, 0777);
    free(dir);
    if (rc < 0) return fail("cannot create directory for %s: %s", link, strerror(errno));
    if (lexists(link) && unlink(link) < 0) return fail("cannot replace %s: %s", link, strerror(errno));
    if (symlink(target, link) < 0) return fail("cannot create symlink %s: %s", link, strerror(errno));
    return E_OK;
}

static int copy_regular(const char *src, const char *dst) {
    int in = open(src, O_RDONLY);
    if (in < 0) return fail("cannot open %s: %s", src, strerror(errno));
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (out < 0) { int e = errno; close(in); return fail("cannot create %s: %s", dst, strerror(e)); }
    char *buf = xmalloc(1 << 16);
    int rc = E_OK;
    for (;;) {
        ssize_t n = read(in, buf, 1 << 16);
        if (n < 0) { if (errno == EINTR) continue; rc = fail("cannot read %s: %s", src, strerror(errno)); break; }
        if (n == 0) break;
        for (ssize_t off = 0; off < n;) {
            ssize_t w = write(out, buf + off, (size_t)(n - off));
            if (w < 0) { if (errno == EINTR) continue; rc = fail("cannot write %s: %s", dst, strerror(errno)); goto done; }
            off += w;
        }
    }
done:
    free(buf);
    close(in);
    if (close(out) < 0 && !rc) rc = fail("cannot write %s: %s", dst, strerror(errno));
    return rc;
}

typedef struct { char *path; struct stat st; } Item;

static int cmp_item(const void *a, const void *b) { return strcmp(((const Item *)a)->path, ((const Item *)b)->path); }

static int copy_tree(const char *src, const char *dst, bool progress, int *count) {
    Item *items = NULL;
    size_t nitems = 0, cap = 0;
    SL stack = {0};
    sl_push(&stack, xstrdup(src));
    int rc = E_OK;
    while (stack.n && !rc) {
        char *d = stack.v[--stack.n];
        DIR *dir = opendir(d);
        if (!dir) { rc = fail("cannot read directory %s: %s", d, strerror(errno)); free(d); break; }
        struct dirent *e;
        SL names = {0};
        while ((e = readdir(dir)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) sl_push(&names, xstrdup(e->d_name));
        closedir(dir);
        for (size_t i = 0; i < names.n && !rc; i++) {
            if (nitems == cap) { cap = cap ? cap * 2 : 1024; items = xrealloc(items, cap * sizeof *items); }
            items[nitems].path = path_join(d, names.v[i]);
            if (lstat(items[nitems].path, &items[nitems].st) < 0) {
                rc = fail("cannot stat %s: %s", items[nitems].path, strerror(errno));
                free(items[nitems].path);
                break;
            }
            if (S_ISDIR(items[nitems].st.st_mode)) sl_push(&stack, xstrdup(items[nitems].path));
            nitems++;
        }
        sl_free(&names);
        free(d);
    }
    sl_free(&stack);
    if (!rc) qsort(items, nitems, sizeof *items, cmp_item);
    if (!rc && mkdir_p(dst, 0777) < 0) rc = fail("cannot create %s: %s", dst, strerror(errno));

    size_t srclen = strlen(src);
    Item *dirs = xmalloc((nitems + 1) * sizeof *dirs);
    char **dirout = xmalloc((nitems + 1) * sizeof *dirout);
    size_t ndirs = 0;
    double last = 0;
    for (size_t i = 0; i < nitems && !rc; i++) {
        if ((rc = tick())) break;
        const char *path = items[i].path;
        const struct stat *st = &items[i].st;
        const char *rel = path + srclen;
        while (*rel == '/') rel++;
        char *out = path_join(dst, rel);
        mode_t mode = st->st_mode;
        if (S_ISDIR(mode)) {
            struct stat os;
            if (lstat(out, &os) == 0 && !S_ISDIR(os.st_mode)) unlink(out);
            if (mkdir_p(out, 0777) < 0) rc = fail("cannot create %s: %s", out, strerror(errno));
            dirs[ndirs] = items[i];
            dirout[ndirs++] = out;
            out = NULL;
        } else {
            struct stat os;
            if (lstat(out, &os) == 0) {
                if (S_ISDIR(os.st_mode)) rc = fail("cannot replace directory with file: %s", out);
                else if (unlink(out) < 0) rc = fail("cannot replace %s: %s", out, strerror(errno));
            }
            if (!rc) {
                if (S_ISLNK(mode)) {
                    char target[PATH_MAX];
                    ssize_t n = readlink(path, target, sizeof target - 1);
                    if (n < 0) rc = fail("cannot read link %s: %s", path, strerror(errno));
                    else {
                        target[n] = 0;
                        if (symlink(target, out) < 0) rc = fail("cannot create symlink %s: %s", out, strerror(errno));
                        else chown_like(out, st, false);
                    }
                } else if (S_ISREG(mode)) {
                    rc = copy_regular(path, out);
                    if (!rc) {
                        chown_like(out, st, true);
                        chmod(out, st->st_mode & 07777);
                        struct timespec ts[2] = {st->st_atim, st->st_mtim};
                        utimensat(AT_FDCWD, out, ts, 0);
                    }
                } else if (S_ISCHR(mode) || S_ISBLK(mode)) {
                    if (mknod(out, mode, st->st_rdev) == 0) chown_like(out, st, true);
                    else if (errno == EPERM || errno == EACCES) m_log("  skipped device node (need root): %s", rel);
                    else rc = fail("cannot create device node %s: %s", out, strerror(errno));
                } else if (S_ISFIFO(mode)) {
                    if (mkfifo(out, mode & 07777) < 0) rc = fail("cannot create fifo %s: %s", out, strerror(errno));
                } else {
                    m_log("  skipped special file: %s", rel);
                }
            }
            free(out);
        }
        double now = now_mono();
        if (progress && (now - last > 0.05 || i + 1 == nitems)) {
            last = now;
            m_update((double)(i + 1) / (double)nitems, "%zu/%zu files", i + 1, nitems);
        }
    }
    if (!rc) {
        for (size_t i = ndirs; i-- > 0;) {
            chown_like(dirout[i], &dirs[i].st, true);
            chmod(dirout[i], dirs[i].st.st_mode & 07777);
            struct timespec ts[2] = {dirs[i].st.st_atim, dirs[i].st.st_mtim};
            utimensat(AT_FDCWD, dirout[i], ts, 0);
        }
    }
    for (size_t i = 0; i < ndirs; i++) free(dirout[i]);
    free(dirout);
    free(dirs);
    for (size_t i = 0; i < nitems; i++) free(items[i].path);
    free(items);
    if (!rc && count) *count = (int)nitems;
    return rc;
}
