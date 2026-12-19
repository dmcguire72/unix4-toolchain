#define W_CHECK TMP "/check"
#define T0 1700000000LL

static char root_dir[MAX_PATH * 2];

static void init_root_dir(void) {
    DWORD n = GetCurrentDirectoryA((DWORD)sizeof root_dir, root_dir);
    if (n == 0 || n >= sizeof root_dir) root_dir[0] = '\0';
    for (char *p = root_dir; *p; ++p) if (*p == '\\') *p = '/';
}

static const char *abs_path(const char *rel) {
    return temp_sprintf("%s/%s", root_dir, rel);
}

static const char *tool(const char *name) {
    return temp_sprintf("%s/" BIN "/%s.exe", root_dir, name);
}

static void append_quoted_arg(String_Builder *sb, const char *a) {
    size_t bs = 0;
    sb_append(sb, '"');
    for (; *a; ++a) {
        if (*a == '\\') {
            bs++;
        } else {
            if (*a == '"') for (bs++; bs > 0; bs--) sb_append(sb, '\\');
            bs = 0;
        }
        sb_append(sb, *a);
    }
    while (bs-- > 0) sb_append(sb, '\\');
    sb_append(sb, '"');
}

static int run_cmd(const char *cwd, const char *out, const char *tmpdir, Cmd *cmd) {
    String_Builder line = {0};
    for (size_t i = 0; i < cmd->count; ++i) {
        if (i) sb_append(&line, ' ');
        append_quoted_arg(&line, cmd->items[i]);
    }
    sb_append_null(&line);

    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE o = CreateFileA(out ? out : "NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    int rc = -1;

    if (in != INVALID_HANDLE_VALUE && o != INVALID_HANDLE_VALUE) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof si);
        memset(&pi, 0, sizeof pi);
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in;
        si.hStdOutput = o;
        si.hStdError = o;
        if (tmpdir) SetEnvironmentVariableA("TMPDIR", tmpdir);
        fflush(NULL);
        if (CreateProcessA(NULL, line.items, NULL, NULL, TRUE, 0, NULL, cwd, &si, &pi)) {
            DWORD code = 1;
            WaitForSingleObject(pi.hProcess, INFINITE);
            if (!GetExitCodeProcess(pi.hProcess, &code)) code = 1;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            rc = (int)code;
        } else {
            nob_log(NOB_ERROR, "could not start %s (error %lu)", cmd->items[0], GetLastError());
        }
    }
    if (in != INVALID_HANDLE_VALUE) CloseHandle(in);
    if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
    sb_free(line);
    cmd->count = 0;
    return rc;
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static bool list_dir(const char *dir, File_Paths *out) {
    File_Paths all = {0};
    if (!read_entire_dir(dir, &all)) return false;
    for (size_t i = 0; i < all.count; ++i) {
        if (strcmp(all.items[i], ".") == 0 || strcmp(all.items[i], "..") == 0) continue;
        da_append(out, all.items[i]);
    }
    da_free(all);
    qsort(out->items, out->count, sizeof out->items[0], cmp_str);
    return true;
}

static bool is_dir(const char *path) {
    DWORD a = GetFileAttributesA(path);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static void rm_tree(const char *path) {
    DWORD a = GetFileAttributesA(path);
    if (a == INVALID_FILE_ATTRIBUTES) return;
    if (a & FILE_ATTRIBUTE_DIRECTORY) {
        size_t mark = temp_save();
        File_Paths names = {0};
        if (list_dir(path, &names)) {
            for (size_t i = 0; i < names.count; ++i)
                rm_tree(temp_sprintf("%s/%s", path, names.items[i]));
        }
        da_free(names);
        temp_rewind(mark);
        RemoveDirectoryA(path);
    } else {
        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileA(path);
    }
}

static bool fresh_dir(const char *path) {
    rm_tree(path);
    return mkdir_if_not_exists(path);
}

static bool set_mtime(const char *path, long long epoch) {
    HANDLE h = CreateFileA(path, FILE_WRITE_ATTRIBUTES,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    ULARGE_INTEGER u;
    u.QuadPart = (ULONGLONG)(epoch + 11644473600LL) * 10000000ULL;
    FILETIME ft;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    BOOL ok = SetFileTime(h, NULL, &ft, &ft);
    CloseHandle(h);
    return ok != 0;
}

static bool path_ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

static void touch_tree(const char *dir, long long epoch, bool skip_archives) {
    size_t mark = temp_save();
    File_Paths names = {0};
    if (list_dir(dir, &names)) {
        for (size_t i = 0; i < names.count; ++i) {
            const char *p = temp_sprintf("%s/%s", dir, names.items[i]);
            if (is_dir(p)) touch_tree(p, epoch, skip_archives);
            else if (!(skip_archives && path_ends_with(p, ".a"))) set_mtime(p, epoch);
        }
    }
    da_free(names);
    temp_rewind(mark);
}
