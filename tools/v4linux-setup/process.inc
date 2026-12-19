typedef struct { pid_t pid; int fd; } Proc;
enum { PM_BOTH, PM_STDOUT, PM_STDERR };

static int proc_start(char *const argv[], int mode, Proc *p) {
    int out[2], ctl[2];
    if (pipe2(out, O_CLOEXEC) < 0) return -1;
    if (pipe2(ctl, O_CLOEXEC) < 0) { int e = errno; close(out[0]); close(out[1]); errno = e; return -1; }
    fflush(NULL);
    pid_t pid = fork();
    if (pid < 0) { int e = errno; close(out[0]); close(out[1]); close(ctl[0]); close(ctl[1]); errno = e; return -1; }
    if (pid == 0) {
        int devnull = open("/dev/null", O_RDWR);
        dup2(devnull, STDIN_FILENO);
        dup2(mode == PM_STDERR ? devnull : out[1], STDOUT_FILENO);
        dup2(mode == PM_STDOUT ? devnull : out[1], STDERR_FILENO);
        execvp(argv[0], argv);
        int e = errno;
        write(ctl[1], &e, sizeof e);
        _exit(127);
    }
    close(out[1]);
    close(ctl[1]);
    int child_errno = 0;
    ssize_t got;
    do got = read(ctl[0], &child_errno, sizeof child_errno); while (got < 0 && errno == EINTR);
    close(ctl[0]);
    if (got == (ssize_t)sizeof child_errno) {
        close(out[0]);
        waitpid(pid, NULL, 0);
        errno = child_errno;
        return -1;
    }
    fcntl(out[0], F_SETFL, fcntl(out[0], F_GETFL) | O_NONBLOCK);
    p->pid = pid;
    p->fd = out[0];
    return 0;
}

static bool proc_drain(Proc *p, Buf *b) {
    char tmp[16384];
    for (;;) {
        ssize_t n = read(p->fd, tmp, sizeof tmp);
        if (n > 0) { buf_add(b, tmp, (size_t)n); continue; }
        if (n == 0) return false;
        if (errno == EINTR) continue;
        return errno == EAGAIN || errno == EWOULDBLOCK;
    }
}

static int proc_wait(Proc *p) {
    int status = 0;
    close(p->fd);
    while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) { }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return -WTERMSIG(status);
    return -1;
}

static void proc_kill(Proc *p) {
    kill(p->pid, SIGTERM);
    proc_wait(p);
}

static int proc_collect(Proc *p, Buf *out, double timeout, int *status) {
    double t0 = now_mono();
    for (;;) {
        struct pollfd pfd = {p->fd, POLLIN, 0};
        poll(&pfd, 1, 100);
        bool open_ = proc_drain(p, out);
        if (g_cancel) { proc_kill(p); return E_CANCEL; }
        if (!open_) break;
        if (timeout > 0 && now_mono() - t0 > timeout) { proc_kill(p); *status = -1000; return E_OK; }
    }
    *status = proc_wait(p);
    return E_OK;
}

static char *last_line(const char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r')) n--;
    size_t start = n;
    while (start && s[start - 1] != '\n') start--;
    return strndup(s + start, n - start);
}

static void strip_inplace(char *s) {
    size_t n = strlen(s), a = 0;
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    while (s[a] && isspace((unsigned char)s[a])) a++;
    if (a) memmove(s, s + a, strlen(s + a) + 1);
}
