// usage (linux):
// $ cc build.c -o build
// $ ./build [all|strip|clean]...
//
// usage (windows):
// > gcc build.c -o build.exe          (mingw gcc)
// > clang build.c -o build.exe        (mingw clang, or msvc clang)
// > clang-cl build.c
// > cl build.c
// > build [all|clean|debug|strip|check|check-as|check-cc|check-ld|check-ar
//          |check-strip|check-dump|dis-check]...
//
// this will rebuild itself if the source file is changed 
// after the first build (given this files name is not changed)

#ifdef _WIN32
#  if defined(__clang__) && defined(_MSC_VER) && !defined(_ISO_VOLATILE)
#    define HOST_CC "clang-cl"
#    define HOST_CC_IS_CL_STYLE
#  elif defined(__clang__)
#    define HOST_CC "clang"
#  elif defined(__GNUC__)
#    define HOST_CC "gcc"
#  elif defined(_MSC_VER)
#    define HOST_CC "cl"
#    define HOST_CC_IS_CL_STYLE
#  else
#    error "unsupported compiler: use gcc, clang, clang-cl or cl"
#  endif
#  ifdef HOST_CC_IS_CL_STYLE
#    define NOB_REBUILD_URSELF(binary_path, source_path) HOST_CC, "/nologo", \
         nob_temp_sprintf("/Fe:%s", (binary_path)), nob_temp_sprintf("/Fo%s.obj", (binary_path)), source_path
#  else
#    define NOB_REBUILD_URSELF(binary_path, source_path) HOST_CC, "-o", binary_path, source_path
#  endif
#endif

#define NOB_IMPLEMENTATION
#define NOB_NO_ECHO
#define NOBDEF static inline
#include "tools/nob.h"

#define USR "usr"
#define BIN "bin"
#define TMP "tmp"
#define C_SRC USR "/c"
#define S1_SRC USR "/source/s1"
#define BLD TMP "/build"
#define OBJ TMP "/obj"
#define DEP TMP "/deps"
#define V4RUN "tools/v4run"

static bool verbose = false;

static void echo_cmd(Cmd cmd) {
    if (!verbose) return;
    String_Builder sb = {0};
    cmd_render(cmd, &sb);
    sb_append_null(&sb);
    puts(sb.items);
    fflush(stdout);
    sb_free(sb);
}

#undef cmd_run
#define cmd_run(cmd, ...) (echo_cmd(*(cmd)), nob_cmd_run(cmd, ##__VA_ARGS__))

static Procs procs = {0};

static void log_action(const char *action, const char *target) {
    if (!verbose) printf("  %-7s %s\n", action, target);
}

static bool make_dir(const char *path) {
    if (!file_exists(path)) {
        log_action("MKDIR", path);
        if (verbose) printf("mkdir %s\n", path);
        return mkdir_if_not_exists(path);
    }
    return true;
}

#ifdef _WIN32

#define EMU "tools/emulator"
#define EMU_WIN32 EMU "/win32"
#define W_OBJ OBJ "/v4win"
#define W_EXE BIN "/v4win.exe"
#define W_DIS BIN "/v4-disasm.exe"
#define W_RUN BIN "/v4run.exe"
#define W_STAMP W_OBJ "/build.cfg"
#define W_CORE_RC EMU_WIN32 "/emu.rc"
#define W_RUN_RC V4RUN "/launcher.rc"

static const char *win_src[] = {
    EMU"/cpu.c",    EMU"/fpu.c",    EMU"/hooks.c",   EMU"/loader.c",
    EMU"/memory.c", EMU"/state.c",  EMU"/symbols.c", EMU"/trace.c",
    EMU_WIN32"/host.c",    EMU_WIN32"/image.c",   EMU_WIN32"/filesystem.c",
    EMU_WIN32"/main.c",    EMU_WIN32"/path.c",    EMU_WIN32"/process.c",
    EMU_WIN32"/signals.c", EMU_WIN32"/syscalls.c", EMU_WIN32"/dump.c"
};

typedef struct {
    const char *cc;
    bool cl_style;
    bool msvc_abi;
    bool debug;
} Toolchain;

static bool detect_toolchain(Toolchain *tc) {
    const char *env = getenv("CC");
    tc->cc = env && *env ? env : HOST_CC;

    const char *slash = strrchr(tc->cc, '\\');
    const char *name = path_name(slash ? slash + 1 : tc->cc);
    char *lower = temp_strdup(name);
    for (char *p = lower; *p; ++p) *p = (char)tolower((unsigned char)*p);

    if (strstr(lower, "clang-cl") || strcmp(lower, "cl") == 0 || strcmp(lower, "cl.exe") == 0) {
        tc->cl_style = tc->msvc_abi = true;
        return true;
    }

    const char *out = TMP "/v4win-target.txt";
    Cmd cmd = {0};
    cmd_append(&cmd, tc->cc, "-dumpmachine");
    if (!cmd_run(&cmd, .stdout_path = out)) {
        nob_log(NOB_ERROR, "could not run `%s`: is it in PATH?", tc->cc);
        return false;
    }
    String_Builder sb = {0};
    if (!read_entire_file(out, &sb)) return false;
    sb_append_null(&sb);
    tc->msvc_abi = strstr(sb.items, "msvc") != NULL;
    sb_free(sb);
    delete_file(out);
    return true;
}

static void append_cflags(Cmd *cmd, const Toolchain *tc) {
    if (tc->cl_style) {
        cmd_append(cmd, "/nologo", "/W3", "/utf-8");
        if (tc->debug) cmd_append(cmd, "/Od", "/Z7", "/MTd", "/D_DEBUG");
        else           cmd_append(cmd, "/O2", "/MT", "/DNDEBUG");
    } else {
        cmd_append(cmd, "-Wall", "-Wextra", "-Wno-unused-parameter");
        if (tc->debug) cmd_append(cmd, "-O0", "-g");
        else           cmd_append(cmd, "-O2");
    }

    cmd_append(cmd, "-I" EMU, "-I" EMU_WIN32, "-Itools/common", "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00");
    if (tc->msvc_abi) cmd_append(cmd, "-D_CRT_SECURE_NO_WARNINGS", "-D_CRT_NONSTDC_NO_WARNINGS");
    else              cmd_append(cmd, "-D__USE_MINGW_ANSI_STDIO=1");
}

static const char *find_windres(const char *cc) {
    const char *env = getenv("WINDRES");
    if (env && *env) return env;
    if (strstr(cc, "clang")) return "llvm-windres";
    String_View sv = sv_from_cstr(cc);
    sv_chop_suffix(&sv, sv_from_cstr(".exe"));
    if (sv_chop_suffix(&sv, sv_from_cstr("-gcc"))) return temp_sprintf(SV_Fmt"-windres", SV_Arg(sv));
    return "windres";
}

static const char *res_path(const Toolchain *tc, const char *dir, const char *name) {
    return temp_sprintf("%s/%s%s", dir, name, tc->msvc_abi ? ".res" : ".res.o");
}

static bool build_rc(const Toolchain *tc, bool force, const char *rc,
                     const char *res, bool async) {
    int rebuild = force ? 1 : needs_rebuild1(res, rc);
    if (rebuild < 0) return false;
    if (!rebuild) return true;

    char *inc = temp_strdup(rc);
    char *slash = strrchr(inc, '/');
    if (slash) *slash = '\0'; else strcpy(inc, ".");

    log_action("RC", res);
    Cmd cmd = {0};
    if (tc->msvc_abi) {
        const char *env = getenv("RC");
        cmd_append(&cmd, env && *env ? env : "rc",
                   "/nologo", "/I", inc, "/fo", res, rc);
    } else {
        cmd_append(&cmd, find_windres(tc->cc),
                   "-I", inc, rc, "-O", "coff", "-o", res);
    }
    return async ? cmd_run(&cmd, .async = &procs) : cmd_run(&cmd);
}

static bool append_headers(const char *dir, File_Paths *deps) {
    File_Paths names = {0};
    if (!read_entire_dir(dir, &names)) return false;
    for (size_t i = 0; i < names.count; ++i) {
        if (sv_ends_with_cstr(sv_from_cstr(names.items[i]), ".h")) {
            da_append(deps, temp_sprintf("%s/%s", dir, names.items[i]));
        }
    }
    da_free(names);
    return true;
}

#define W_TOOLS TMP "/tools"
#define W_STACK 8388608

static bool build_tool(const Toolchain *tc, bool force, const char **srcs,
                       size_t nsrcs, const char *exe, const char *inc,
                       bool shell32, const char *rc, bool async) {
    File_Paths deps = {0};
    da_append_many(&deps, srcs, nsrcs);
    if (rc) da_append(&deps, rc);
    if (!append_headers(C_SRC, &deps) || !append_headers(S1_SRC, &deps) ||
        !append_headers("tools/common", &deps)) return false;
    int rebuild = force ? 1 : needs_rebuild(exe, deps.items, deps.count);
    da_free(deps);
    if (rebuild < 0) return false;
    if (!rebuild) return true;

    log_action("CC", exe);
    String_View name = sv_from_cstr(path_name(exe));
    sv_chop_suffix(&name, sv_from_cstr(".exe"));
    const char *objdir = temp_sprintf(W_TOOLS"/"SV_Fmt, SV_Arg(name));
    if (!make_dir(objdir)) return false;

    const char *res = NULL;
    if (rc) {
        res = res_path(tc, objdir, temp_sprintf(SV_Fmt, SV_Arg(name)));
        if (!build_rc(tc, true, rc, res, false)) return false;
    }

    Cmd cmd = {0};
    cmd_append(&cmd, tc->cc);
    append_cflags(&cmd, tc);
    if (inc) cmd_append(&cmd, temp_sprintf("-I%s", inc));
    if (!tc->cl_style) cmd_append(&cmd, "-Wno-implicit-fallthrough");
    da_append_many(&cmd, srcs, nsrcs);
    if (res) cmd_append(&cmd, res);

    if (tc->cl_style) {
        cmd_append(&cmd, temp_sprintf("/Fo%s/", objdir),
                   temp_sprintf("/Fe:%s", exe));
        cmd_append(&cmd, "/link", temp_sprintf("/STACK:%d", W_STACK));
        if (shell32) cmd_append(&cmd, "shell32.lib");
    } else if (tc->msvc_abi) {
        cmd_append(&cmd, "-o", exe, temp_sprintf("-Wl,/STACK:%d", W_STACK));
        if (shell32) cmd_append(&cmd, "-Wl,/DEFAULTLIB:shell32.lib");
    } else {
        cmd_append(&cmd, "-o", exe, temp_sprintf("-Wl,--stack,%d", W_STACK));
        if (shell32) cmd_append(&cmd, "-lshell32");
        cmd_append(&cmd, "-lm");
        if (strcmp(path_name(exe), "v4-tp.exe") == 0)
            cmd_append(&cmd, "-municode");
    }

    return async ? cmd_run(&cmd, .async = &procs) : cmd_run(&cmd);
}

static const char *w_tool_names[] = {
    "v4-cc", "v4-cc0", "v4-cc1", "v4-cvopt", "v4-as", "v4-as2",
    "v4-ld", "v4-ar", "v4-strip", "v4-tp", "v4-dumpinfo"
};

static const char *w_extra_names[] = { "v4win", "v4-disasm", "v4run" };

static bool build_toolchain(const Toolchain *tc, bool force) {
    if (!make_dir(BLD)) return false;

    #define TOOL(exe, inc, shell32, async, ...) do { \
        const char *s_[] = { __VA_ARGS__ }; \
        if (!build_tool(tc, force, s_, ARRAY_LEN(s_), BIN "/v4-" exe ".exe", inc, shell32, NULL, async)) return false; \
    } while (0)

    TOOL("cvopt", NULL, false, false, C_SRC"/cvopt.c");
    const char *tabs[] = {"regtab", "efftab", "cctab", "sptab"};
    for (size_t i = 0; i < ARRAY_LEN(tabs); ++i) {
        const char *src = temp_sprintf("tables/%s.s", tabs[i]);
        const char *dst = temp_sprintf(BLD"/%s.c", tabs[i]);
        const char *deps[] = {src, BIN"/v4-cvopt.exe"};
        int rebuild = needs_rebuild(dst, deps, 2);
        if (rebuild < 0) return false;
        if (!rebuild) continue;
        log_action("CVOPT", dst);
        Cmd cmd = {0};
        cmd_append(&cmd, ".\\" BIN "\\v4-cvopt.exe", src, dst);
        if (!cmd_run(&cmd)) return false;
    }

    TOOL("cc0", C_SRC, false, true, C_SRC"/cc0.c", C_SRC"/cc0t.c", C_SRC"/ccrt.c");
    TOOL("cc1", C_SRC, false, true, C_SRC"/cc1.c", C_SRC"/cc1t.c", C_SRC"/ccrt.c",
         BLD"/regtab.c", BLD"/efftab.c", BLD"/cctab.c", BLD"/sptab.c");
    TOOL("cc",       NULL, false, true, C_SRC"/cc11.c");
    TOOL("as",       NULL, false, true, S1_SRC"/as1.c", S1_SRC"/astab.c");
    TOOL("as2",      NULL, false, true, S1_SRC"/as2.c", S1_SRC"/astab.c");
    TOOL("ld",       NULL, false, true, S1_SRC"/ld.c");
    TOOL("ar",       NULL, false, true, S1_SRC"/ar.c");
    TOOL("strip",    NULL, false, true, S1_SRC"/strip.c");
    TOOL("tp",       NULL, true,  true, S1_SRC"/tp-win.c");
    TOOL("dumpinfo", "tools/common", false, true, "tools/dumpinfo/dumpinfo.c");
    #undef TOOL
    return procs_flush(&procs);
}

static bool remove_dir_files(const char *dir) {
    if (!file_exists(dir)) return true;
    File_Paths names = {0};
    if (!read_entire_dir(dir, &names)) return false;
    for (size_t i = 0; i < names.count; ++i) {
        if (strcmp(names.items[i], ".") == 0 || strcmp(names.items[i], "..") == 0) continue;
        const char *path = temp_sprintf("%s/%s", dir, names.items[i]);
        if (get_file_type(path) == FILE_DIRECTORY) {
            if (!remove_dir_files(path)) return false;
        } else if (!delete_file(path)) return false;
    }
    da_free(names);
    return RemoveDirectoryA(dir);
}

static bool build_v4win(const Toolchain *tc) {
    const char *dirs[] = { TMP, BIN, OBJ, W_OBJ, TMP "/tools" };
    for (size_t i = 0; i < ARRAY_LEN(dirs); ++i) {
        if (!make_dir(dirs[i])) return false;
    }

    Cmd cfg = {0};
    cmd_append(&cfg, tc->cc, tc->msvc_abi ? "msvc" : "mingw");
    append_cflags(&cfg, tc);

    String_Builder stamp = {0}, old = {0};
    cmd_render(cfg, &stamp);
    bool force = !file_exists(W_STAMP) || !read_entire_file(W_STAMP, &old) ||
                 old.count != stamp.count ||
                 memcmp(old.items, stamp.items, stamp.count) != 0;
    if (force && file_exists(W_STAMP) && !delete_file(W_STAMP)) return false;

    File_Paths headers = {0};
    if (!append_headers(EMU, &headers) ||
        !append_headers(EMU_WIN32, &headers) ||
        !append_headers("tools/common", &headers)) return false;

    File_Paths objs = {0};
    bool stale[ARRAY_LEN(win_src)];

    for (size_t i = 0; i < ARRAY_LEN(win_src); ++i) {
        String_View name = sv_from_cstr(path_name(win_src[i]));
        sv_chop_suffix(&name, sv_from_cstr(".c"));
        const char *obj = temp_sprintf(
            W_OBJ"/"SV_Fmt"%s",
            SV_Arg(name),
            tc->cl_style ? ".obj" : ".o"
        );
        da_append(&objs, obj);

        File_Paths deps = {0};
        da_append(&deps, win_src[i]);
        da_append_many(&deps, headers.items, headers.count);

        int rebuild = force ? 1 : needs_rebuild(obj, deps.items, deps.count);
        da_free(deps);
        if (rebuild < 0) return false;
        stale[i] = rebuild > 0;
    }

    for (size_t i = 0; i < ARRAY_LEN(win_src); ++i) {
        if (!stale[i]) continue;

        const char *src = win_src[i];
        const char *obj = objs.items[i];
        log_action("CC", obj);

        Cmd cmd = {0};
        cmd_append(&cmd, tc->cc);
        append_cflags(&cmd, tc);

        if (tc->cl_style)
            cmd_append(&cmd, "/c", src, temp_sprintf("/Fo%s", obj));
        else
            cmd_append(&cmd, "-c", src, "-o", obj);

        if (!cmd_run(&cmd, .async = &procs)) return false;
    }

    const char *res = res_path(tc, W_OBJ, "v4win");
    if (!build_rc(tc, force, W_CORE_RC, res, true)) return false;

    if (!procs_flush(&procs)) return false;
    da_append(&objs, res);

    int rebuild = force ? 1 : needs_rebuild(W_EXE, objs.items, objs.count);
    if (rebuild < 0) return false;

    if (rebuild) {
        log_action("LD", W_EXE);
        Cmd cmd = {0};
        cmd_append(&cmd, tc->cc);

        if (tc->cl_style) {
            cmd_append(&cmd, "/nologo",
                       tc->debug ? "/MTd" : "/MT",
                       "/Fe:" W_EXE);
            da_append_many(&cmd, objs.items, objs.count);
            cmd_append(&cmd, "/link", "/SUBSYSTEM:CONSOLE");

            if (tc->debug) cmd_append(&cmd, "/DEBUG");

            cmd_append(&cmd, "kernel32.lib", "shell32.lib", "advapi32.lib");
        } else {
            if (tc->debug) cmd_append(&cmd, "-g");

            cmd_append(&cmd, "-o", W_EXE);
            da_append_many(&cmd, objs.items, objs.count);

            if (tc->msvc_abi) {
                cmd_append(&cmd,
                    "-Wl,/SUBSYSTEM:CONSOLE",
                    "-Wl,/DEFAULTLIB:kernel32.lib",
                    "-Wl,/DEFAULTLIB:shell32.lib",
                    "-Wl,/DEFAULTLIB:advapi32.lib"
                );
            } else {
                cmd_append(&cmd, "-lshell32", "-ladvapi32");
            }
        }

        if (!cmd_run(&cmd, .dont_reset = false)) return false;
    }

    const char *dis_src[] = { "tools/v4dis/v4dis.c" };
    const char *run_src[] = { V4RUN "/win32.c" };

    if (!build_tool(tc, force, dis_src, 1, W_DIS, NULL, false, NULL, false))
        return false;
    if (!build_tool(tc, force, run_src, 1, W_RUN, NULL, true, W_RUN_RC, false))
        return false;
    if (!build_toolchain(tc, force)) return false;

    return write_entire_file(W_STAMP, stamp.items, stamp.count);
}

static bool clean_v4win(void) {
    log_action("CLEAN", BIN "/*.exe " W_OBJ " " W_TOOLS " " BLD);
    if (!remove_dir_files(W_OBJ) || !remove_dir_files(W_TOOLS) || !remove_dir_files(BLD) ||
        !remove_dir_files(TMP "/check")) return false;
    const char *names[] = { "v4win", "v4dis", "v4-disasm", "v4run" };
    const char *exts[] = { "exe", "pdb", "ilk" };
    for (size_t j = 0; j < ARRAY_LEN(exts); ++j) {
        for (size_t i = 0; i < ARRAY_LEN(names) + ARRAY_LEN(w_tool_names); ++i) {
            const char *n = i < ARRAY_LEN(names) ? names[i] : w_tool_names[i - ARRAY_LEN(names)];
            const char *path = temp_sprintf(BIN "/%s.%s", n, exts[j]);
            if (file_exists(path) && !delete_file(path)) return false;
        }
    }
    return true;
}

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

static void drop_cr(String_Builder *sb) {
    size_t o = 0;
    for (size_t i = 0; i < sb->count; ++i)
        if (sb->items[i] != '\r') sb->items[o++] = sb->items[i];
    sb->count = o;
}

static bool slurp(const char *path, String_Builder *sb, bool text) {
    if (!file_exists(path)) return false;
    if (!read_entire_file(path, sb)) return false;
    if (text) drop_cr(sb);
    return true;
}

static bool same_bytes(const String_Builder *a, const String_Builder *b) {
    return a->count == b->count && (a->count == 0 || memcmp(a->items, b->items, a->count) == 0);
}

static bool files_equal(const char *a, const char *b, bool text) {
    String_Builder x = {0}, y = {0};
    bool ok = slurp(a, &x, text) && slurp(b, &y, text) && same_bytes(&x, &y);
    sb_free(x);
    sb_free(y);
    return ok;
}

static void show_text_diff(const String_Builder *want, const String_Builder *got) {
    size_t pw = 0, pg = 0, shown = 0;
    for (int line = 1; (pw < want->count || pg < got->count) && shown < 5; ++line) {
        size_t ew = pw, eg = pg;
        while (ew < want->count && want->items[ew] != '\n') ew++;
        while (eg < got->count && got->items[eg] != '\n') eg++;
        if (ew - pw != eg - pg || memcmp(want->items + pw, got->items + pg, ew - pw) != 0) {
            printf("    line %d:\n      expected: %.*s\n      got:      %.*s\n",
                   line, (int)(ew - pw), want->items + pw, (int)(eg - pg), got->items + pg);
            shown++;
        }
        pw = ew < want->count ? ew + 1 : ew;
        pg = eg < got->count ? eg + 1 : eg;
    }
}

static bool all_chars(const char *s, size_t n, const char *set) {
    if (n == 0) return false;
    for (size_t i = 0; i < n; ++i) if (!strchr(set, s[i])) return false;
    return true;
}

static void mask_modes(String_Builder *sb) {
    String_Builder o = {0};
    size_t i = 0;
    while (i < sb->count) {
        size_t e = i;
        while (e < sb->count && sb->items[e] != '\n') e++;
        const char *l = sb->items + i;
        size_t n = e - i, t[4], k = 0, p = 0;
        bool state = false;
        t[0] = 0;
        for (p = 0; p <= n && k < 4; ++p) {
            if (p == n || l[p] == ' ') { t[k++] = p; }
        }
        if (k == 4 && memchr(l, ' ', n) && t[3] == n) {
            size_t b1 = t[0] + 1, b2 = t[1] + 1, b3 = t[2] + 1;
            state = t[0] > 0 && all_chars(l + b1, t[1] - b1, "01234567") &&
                    t[1] - b1 >= 3 && t[1] - b1 <= 4 &&
                    all_chars(l + b2, t[2] - b2, "0123456789") &&
                    all_chars(l + b3, t[3] - b3, "0123456789");
        }
        if (state) {
            sb_append_buf(&o, l, t[0]);
            sb_append_cstr(&o, " -");
            sb_append_buf(&o, l + t[1], n - t[1]);
        } else {
            sb_append_buf(&o, l, n);
        }
        if (e < sb->count) sb_append(&o, '\n');
        i = e + 1;
    }
    sb_free(*sb);
    *sb = o;
}

static uint32_t cksum_tab[256];

static void cksum_init(void) {
    if (cksum_tab[1]) return;
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
        cksum_tab[i] = c;
    }
}

static void cksum_of(const String_Builder *sb, uint32_t *crc_out, size_t *len_out) {
    uint32_t crc = 0;
    cksum_init();
    for (size_t i = 0; i < sb->count; ++i)
        crc = (crc << 8) ^ cksum_tab[((crc >> 24) ^ (unsigned char)sb->items[i]) & 0xff];
    for (size_t n = sb->count; n; n >>= 8)
        crc = (crc << 8) ^ cksum_tab[((crc >> 24) ^ (n & 0xff)) & 0xff];
    *crc_out = ~crc;
    *len_out = sb->count;
}

static bool append_cksum(String_Builder *out, const char *path) {
    String_Builder data = {0};
    uint32_t crc;
    size_t len;
    if (!slurp(path, &data, false)) return false;
    cksum_of(&data, &crc, &len);
    sb_appendf(out, "%lu %lu", (unsigned long)crc, (unsigned long)len);
    sb_free(data);
    return true;
}

static void trim_in_place(char **sp) {
    char *s = *sp;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    *sp = s;
}

static void split_ws(char *s, Cmd *out) {
    while (*s) {
        while (*s && isspace((unsigned char)*s)) s++;
        if (!*s) break;
        da_append(out, s);
        while (*s && !isspace((unsigned char)*s)) s++;
        if (*s) *s++ = '\0';
    }
}

typedef struct { char **items; size_t count, capacity; } Lines;

static bool read_lines(const char *path, Lines *ls, String_Builder *store) {
    if (!slurp(path, store, true)) {
        nob_log(NOB_ERROR, "cannot read %s", path);
        return false;
    }
    sb_append_null(store);
    char *p = store->items;
    while (*p) {
        char *e = strchr(p, '\n');
        if (e) *e = '\0';
        da_append(ls, p);
        if (!e) break;
        p = e + 1;
    }
    return true;
}

static bool contains(const String_Builder *sb, const char *needle) {
    size_t n = strlen(needle);
    if (n == 0) return true;
    for (size_t i = 0; i + n <= sb->count; ++i)
        if (memcmp(sb->items + i, needle, n) == 0) return true;
    return false;
}

static bool some_line_ends_with(const String_Builder *sb, const char *suffix) {
    size_t n = strlen(suffix), i = 0;
    while (i < sb->count) {
        size_t e = i;
        while (e < sb->count && sb->items[e] != '\n') e++;
        if (e - i >= n && memcmp(sb->items + e - n, suffix, n) == 0) return true;
        i = e + 1;
    }
    return false;
}

static bool report(const char *name, bool ok) {
    printf("%s %s\n", ok ? "ok" : "FAIL", name);
    return ok;
}

static bool name_ends(const char *name, const char *ext) {
    return path_ends_with(name, ext);
}

static bool assemble_to(const char *src_s, const char *name, const char *workdir, const char *out_obj) {
    if (!fresh_dir(workdir)) return false;
    if (!copy_file(src_s, temp_sprintf("%s/%s.s", workdir, name))) return false;
    Cmd c = {0};
    cmd_append(&c, tool("v4-as"), temp_sprintf("%s.s", name));
    run_cmd(workdir, NULL, workdir, &c);
    const char *ao = temp_sprintf("%s/a.out", workdir);
    if (!file_exists(ao)) {
        fprintf(stderr, "assemble failed: %s.s\n", name);
        return false;
    }

    SetFileAttributesA(out_obj, FILE_ATTRIBUTE_NORMAL);
    DeleteFileA(out_obj);
    return nob_rename(ao, out_obj);
}


static bool check_as(void) {
    File_Paths names = {0};
    bool fail = false;
    const char *w = abs_path(W_CHECK "/as");

    if (!list_dir("tests/as/src", &names)) return false;
    for (size_t i = 0; i < names.count; ++i) {
        if (!name_ends(names.items[i], ".s")) continue;
        size_t mark = temp_save();
        char *n = temp_strdup(names.items[i]);
        n[strlen(n) - 2] = '\0';

        fresh_dir(w);
        copy_file(temp_sprintf("tests/as/src/%s.s", n), temp_sprintf("%s/in.s", w));
        Cmd c = {0};
        cmd_append(&c, tool("v4-as"), "in.s");
        run_cmd(w, temp_sprintf("%s/out.txt", w), w, &c);

        const char *got = temp_sprintf("%s/a.out", w);
        const char *want = temp_sprintf("tests/as/expected/%s.out", n);
        bool ok = file_exists(want) ? files_equal(got, want, false) : !file_exists(got);
        ok = ok && files_equal(temp_sprintf("%s/out.txt", w),
                               temp_sprintf("tests/as/expected/%s.err", n), true);
        if (!report(n, ok)) fail = true;
        temp_rewind(mark);
    }
    da_free(names);
    rm_tree(w);
    return !fail;
}

static bool check_cc(void) {
    File_Paths names = {0};
    bool fail = false;
    const char *w = abs_path(W_CHECK "/cc");

    if (!list_dir("tests/cc/src", &names)) return false;
    for (size_t i = 0; i < names.count; ++i) {
        if (!name_ends(names.items[i], ".c")) continue;
        size_t mark = temp_save();
        char *n = temp_strdup(names.items[i]);
        n[strlen(n) - 2] = '\0';

        fresh_dir(w);
        copy_file(temp_sprintf("tests/cc/src/%s.c", n), temp_sprintf("%s/%s.c", w, n));
        Cmd c = {0};
        cmd_append(&c, tool("v4-cc"), "-S", temp_sprintf("%s.c", n));
        run_cmd(w, NULL, w, &c);
        bool ok = files_equal(temp_sprintf("%s/%s.s", w, n),
                              temp_sprintf("tests/cc/expected/%s.s", n), true);
        if (!report(n, ok)) fail = true;
        temp_rewind(mark);
    }
    da_free(names);
    rm_tree(w);
    return !fail;
}

static bool write_head(const char *from, const char *to, size_t n) {
    String_Builder sb = {0};
    if (!slurp(from, &sb, false)) return false;
    bool ok = write_entire_file(to, sb.items, sb.count < n ? sb.count : n);
    sb_free(sb);
    return ok;
}

static bool copy_dir_files(const char *from, const char *to) {
    File_Paths names = {0};
    bool ok = list_dir(from, &names);
    for (size_t i = 0; ok && i < names.count; ++i) {
        const char *p = temp_sprintf("%s/%s", from, names.items[i]);
        if (is_dir(p)) continue;
        ok = copy_file(p, temp_sprintf("%s/%s", to, names.items[i]));
    }
    da_free(names);
    return ok;
}

static bool assemble_ld_objects(const char *scratch, const char *dest, const char **only, size_t nonly) {
    File_Paths names = {0};
    bool ok = list_dir("tests/ld/src", &names);
    for (size_t i = 0; ok && i < names.count; ++i) {
        if (!name_ends(names.items[i], ".s")) continue;
        size_t mark = temp_save();
        char *n = temp_strdup(names.items[i]);
        n[strlen(n) - 2] = '\0';
        bool want = nonly == 0;
        for (size_t k = 0; k < nonly; ++k) if (strcmp(only[k], n) == 0) want = true;
        if (want)
            ok = assemble_to(temp_sprintf("tests/ld/src/%s.s", n), n, scratch,
                             temp_sprintf("%s/%s.o", dest, n));
        temp_rewind(mark);
    }
    da_free(names);
    return ok;
}

static bool check_ld(void) {
    const char *base = abs_path(W_CHECK "/ld");
    const char *src = temp_sprintf("%s/src", base);
    const char *w = temp_sprintf("%s/work", base);
    bool fail = false;

    rm_tree(base);
    if (!mkdir_if_not_exists(base) || !mkdir_if_not_exists(src)) return false;
    if (!assemble_ld_objects(temp_sprintf("%s/as", base), src, NULL, 0)) return false;

    copy_file("tests/ld/lib.a", temp_sprintf("%s/lib.a", src));
    write_entire_file(temp_sprintf("%s/junk.o", src), "hello\n", 6);
    write_head(temp_sprintf("%s/f.o", src), temp_sprintf("%s/trunc.o", src), 100);
    write_head(temp_sprintf("%s/f.o", src), temp_sprintf("%s/trunc2.o", src), 20);
    write_head(temp_sprintf("%s/f.o", src), temp_sprintf("%s/trunc3.o", src), 10);
    write_head(temp_sprintf("%s/lib.a", src), temp_sprintf("%s/tlib.a", src), 200);

    {
        Cmd c = {0};
        cmd_append(&c, tool("v4-ld"), "m.o", "f.o");
        run_cmd(src, NULL, src, &c);
        const char *ao = temp_sprintf("%s/a.out", src);
        if (!file_exists(ao)) { fprintf(stderr, "link failed: m.o f.o\n"); return false; }
        if (!nob_rename(ao, temp_sprintf("%s/linked.o", src))) return false;
    }

    String_Builder store = {0};
    Lines lines = {0};
    if (!read_lines("tests/ld/cases.txt", &lines, &store)) return false;

    for (size_t i = 0; i < lines.count; ++i) {
        char *name = lines.items[i], *args = (char *)"";
        char *bar = strchr(name, '|');
        if (bar) { *bar = '\0'; args = bar + 1; }
        trim_in_place(&name);
        if (!*name || *name == '#') continue;
        for (char *p = name; *p; ) { if (isspace((unsigned char)*p)) memmove(p, p + 1, strlen(p)); else ++p; }

        size_t mark = temp_save();
        fresh_dir(w);
        copy_dir_files(src, w);

        Cmd c = {0};
        cmd_append(&c, tool("v4-ld"));
        split_ws(args, &c);
        const char *outtxt = temp_sprintf("%s/out.txt", w);
        run_cmd(w, outtxt, w, &c);
        da_free(c);

        const char *got = temp_sprintf("%s/a.out", w);
        const char *want = temp_sprintf("tests/ld/expected/%s.out", name);
        bool ok = file_exists(want) ? files_equal(got, want, false) : !file_exists(got);
        ok = ok && files_equal(outtxt, temp_sprintf("tests/ld/expected/%s.err", name), true);
        ok = ok && !file_exists(temp_sprintf("%s/l.out", w));
        if (!report(name, ok)) fail = true;
        temp_rewind(mark);
    }
    da_free(lines);
    sb_free(store);
    rm_tree(base);
    return !fail;
}

static bool mk_yes(const char *dir, const char *name, size_t size) {
    String_Builder sb = {0};
    size_t len = strlen(name) + 1;
    for (size_t i = 0; i < size; ++i)
        sb_append(&sb, (i % len == len - 1) ? '\n' : name[i % len]);
    bool ok = write_entire_file(temp_sprintf("%s/%s", dir, name), sb.items, sb.count);
    sb_free(sb);
    return ok;
}

static bool ar_fixtures(const char *d) {
    static const struct { const char *name; size_t size; } files[] = {
        {"a.o", 1}, {"bb.o", 17}, {"ccc.o", 511}, {"dddddddd.o", 512},
        {"eeeeeeeeee.o", 513}, {"f.o", 1023}, {"g.o", 2000},
        {"odd.o", 1}, {"even.o", 2}, {"empty.o", 0},
        {"big.o", 30001}, {"h.o", 32766},
    };
    size_t mark = temp_save();
    bool ok = mkdir_if_not_exists(temp_sprintf("%s/sub", d));
    for (size_t i = 0; ok && i < ARRAY_LEN(files); ++i)
        ok = mk_yes(d, files[i].name, files[i].size);
    ok = ok && write_entire_file(temp_sprintf("%s/x.c", d), "int x;\n", 7);
    ok = ok && write_entire_file(temp_sprintf("%s/sub/deep.txt", d), "subfile!!", 9);
    ok = ok && copy_file("tests/ld/lib.a", temp_sprintf("%s/lib.a", d));
    for (int i = 1; ok && i <= 4; ++i)
        ok = mk_yes(d, temp_sprintf("h%d.o", i), 40);
    temp_rewind(mark);
    if (ok) touch_tree(d, T0, false);
    return ok;
}

static int count_prefixed(const char *dir, const char *prefix) {
    File_Paths names = {0};
    int n = 0;
    if (list_dir(dir, &names))
        for (size_t i = 0; i < names.count; ++i)
            if (strncmp(names.items[i], prefix, strlen(prefix)) == 0) n++;
    da_free(names);
    return n;
}

static void ar_state(String_Builder *out, const char *w, const char *ardump) {
    size_t mark = temp_save();
    File_Paths top = {0}, order = {0}, sub = {0};

    list_dir(w, &top);
    for (size_t i = 0; i < top.count; ++i)
        if (strcmp(top.items[i], "sub") != 0) da_append(&order, top.items[i]);
    if (list_dir(temp_sprintf("%s/sub", w), &sub))
        for (size_t i = 0; i < sub.count; ++i)
            da_append(&order, temp_sprintf("sub/%s", sub.items[i]));

    for (size_t i = 0; i < order.count; ++i) {
        const char *f = order.items[i];
        const char *full = temp_sprintf("%s/%s", w, f);
        sb_appendf(out, "%s: ", f);
        if (name_ends(f, ".a")) {
            const char *cap = temp_sprintf("%s/../ardump.out", w);
            Cmd c = {0};
            cmd_append(&c, ardump, full);
            run_cmd(w, cap, NULL, &c);
            String_Builder dump = {0};
            if (slurp(cap, &dump, true))
                for (size_t k = 0; k < dump.count; ++k)
                    sb_append(out, dump.items[k] == '\n' ? ';' : dump.items[k]);
            sb_free(dump);
        } else {
            append_cksum(out, full);
        }
        sb_append(out, '\n');
    }
    da_free(top); da_free(order); da_free(sub);
    temp_rewind(mark);
}

static bool build_ardump(const Toolchain *tc, const char *exe) {
    Cmd cmd = {0};
    cmd_append(&cmd, tc->cc);
    if (tc->cl_style) {
        cmd_append(&cmd, "/nologo", "/D_CRT_SECURE_NO_WARNINGS",
                   temp_sprintf("/Fe:%s", exe), temp_sprintf("/Fo%s.obj", exe),
                   "tests/ar/ardump.c");
    } else {
        if (tc->msvc_abi) cmd_append(&cmd, "-D_CRT_SECURE_NO_WARNINGS");
        cmd_append(&cmd, "-o", exe, "tests/ar/ardump.c");
    }
    return cmd_run(&cmd);
}

static bool check_ar(const Toolchain *tc) {
    const char *base = abs_path(W_CHECK "/ar");
    const char *w = temp_sprintf("%s/w", base);
    const char *tmpd = temp_sprintf("%s/tmp", base);
    const char *ardump = temp_sprintf("%s/ardump.exe", base);
    bool fail = false;

    rm_tree(base);
    if (!mkdir_if_not_exists(base)) return false;
    if (!build_ardump(tc, ardump)) return false;

    File_Paths scen = {0};
    if (!list_dir("tests/ar/scenarios", &scen)) return false;
    for (size_t s = 0; s < scen.count; ++s) {
        if (!name_ends(scen.items[s], ".txt")) continue;
        size_t mark = temp_save();
        char *name = temp_strdup(scen.items[s]);
        name[strlen(name) - 4] = '\0';

        fresh_dir(w);
        fresh_dir(tmpd);
        if (!ar_fixtures(w)) { fprintf(stderr, "cannot create fixtures\n"); return false; }

        String_Builder out = {0}, store = {0};
        Lines lines = {0};
        if (!read_lines(temp_sprintf("tests/ar/scenarios/%s.txt", name), &lines, &store)) return false;

        for (size_t i = 0; i < lines.count; ++i) {
            char *args, *rest = lines.items[i];
            while (*rest && isspace((unsigned char)*rest)) rest++;
            if (!*rest) continue;
            char *cmdname = rest;
            while (*rest && !isspace((unsigned char)*rest)) rest++;
            if (*rest) *rest++ = '\0';
            args = rest;
            trim_in_place(&args);

            if (strcmp(cmdname, "ar") == 0) {
                sb_appendf(&out, "$ ar %s\n", args);
                Cmd c = {0};
                cmd_append(&c, tool("v4-ar"));
                split_ws(args, &c);
                const char *cap = temp_sprintf("%s/cap.txt", base);
                run_cmd(w, cap, tmpd, &c);
                da_free(c);
                String_Builder got = {0};
                if (slurp(cap, &got, true)) sb_append_buf(&out, got.items, got.count);
                sb_free(got);
            } else if (strcmp(cmdname, "touch") == 0) {
                char *file = args;
                while (*file && !isspace((unsigned char)*file)) file++;
                char *epoch = args;
                if (*file) *file++ = '\0';
                trim_in_place(&file);
                sb_appendf(&out, "$ touch %s %s\n", epoch, file);
                set_mtime(temp_sprintf("%s/%s", w, file), _atoi64(epoch));
            } else if (strcmp(cmdname, "rm") == 0) {
                sb_appendf(&out, "$ rm %s\n", args);
                const char *p = temp_sprintf("%s/%s", w, args);
                SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(p);
            }
            sb_appendf(&out, "temp files left: %d\n", count_prefixed(tmpd, "vtm"));
            ar_state(&out, w, ardump);
            touch_tree(w, T0, true);
        }

        String_Builder want = {0};
        bool ok = slurp(temp_sprintf("tests/ar/expected/%s.txt", name), &want, true);
        drop_cr(&out);
        ok = ok && same_bytes(&want, &out);
        if (!report(name, ok)) {
            fail = true;
            if (want.count) show_text_diff(&want, &out);
        }
        sb_free(want); sb_free(out); sb_free(store); da_free(lines);
        temp_rewind(mark);
    }
    da_free(scen);
    rm_tree(base);
    return !fail;
}

static bool strip_fixtures(const char *d, const char *scratch) {
    static const char *only[] = { "m", "f", "g" };
    static const struct { const char *name, *opt; } progs[] = {
        {"prog", NULL}, {"progn", "-n"}, {"progr", "-r"}, {"progs", "-s"}, {"progx", "-x"},
    };

    if (!assemble_ld_objects(scratch, d, only, ARRAY_LEN(only))) return false;
    for (size_t i = 0; i < ARRAY_LEN(progs); ++i) {
        Cmd c = {0};
        cmd_append(&c, tool("v4-ld"));
        if (progs[i].opt) cmd_append(&c, progs[i].opt);
        cmd_append(&c, "m.o", "f.o");
        run_cmd(d, NULL, d, &c);
        const char *ao = temp_sprintf("%s/a.out", d);
        if (!file_exists(ao)) { fprintf(stderr, "link failed for %s\n", progs[i].name); return false; }
        if (!nob_rename(ao, temp_sprintf("%s/%s", d, progs[i].name))) return false;
    }
    {
        static const char text[] = "not an object file at all, just text.\n";
        write_entire_file(temp_sprintf("%s/text.txt", d), text, sizeof text - 1);
    }
    write_entire_file(temp_sprintf("%s/empty", d), "", 0);
    write_entire_file(temp_sprintf("%s/two", d), "\007\001", 2);
    write_head(temp_sprintf("%s/prog", d), temp_sprintf("%s/hdronly", d), 16);
    return true;
}

static void strip_state(String_Builder *out, const char *w) {
    size_t mark = temp_save();
    File_Paths names = {0};
    list_dir(w, &names);
    for (size_t i = 0; i < names.count; ++i) {
        const char *full = temp_sprintf("%s/%s", w, names.items[i]);
        if (is_dir(full)) continue;
        sb_appendf(out, "%s - ", names.items[i]);
        append_cksum(out, full);
        sb_append(out, '\n');
    }
    da_free(names);
    temp_rewind(mark);
}

static bool check_strip(void) {
    const char *base = abs_path(W_CHECK "/strip");
    const char *w = temp_sprintf("%s/w", base);
    const char *tmpd = temp_sprintf("%s/tmp", base);
    const char *scratch = temp_sprintf("%s/as", base);
    bool fail = false;

    rm_tree(base);
    if (!mkdir_if_not_exists(base)) return false;

    File_Paths scen = {0};
    if (!list_dir("tests/strip/scenarios", &scen)) return false;
    for (size_t s = 0; s < scen.count; ++s) {
        if (!name_ends(scen.items[s], ".txt")) continue;
        size_t mark = temp_save();
        char *name = temp_strdup(scen.items[s]);
        name[strlen(name) - 4] = '\0';

        fresh_dir(w);
        fresh_dir(tmpd);
        if (!strip_fixtures(w, scratch)) return false;

        String_Builder out = {0}, store = {0};
        Lines lines = {0};
        if (!read_lines(temp_sprintf("tests/strip/scenarios/%s.txt", name), &lines, &store)) return false;

        for (size_t i = 0; i < lines.count; ++i) {
            char *args, *rest = lines.items[i];
            while (*rest && isspace((unsigned char)*rest)) rest++;
            if (!*rest) continue;
            char *cmdname = rest;
            while (*rest && !isspace((unsigned char)*rest)) rest++;
            if (*rest) *rest++ = '\0';
            args = rest;
            trim_in_place(&args);
            sb_appendf(&out, "$ %s %s\n", cmdname, args);

            if (strcmp(cmdname, "strip") == 0) {
                Cmd c = {0};
                cmd_append(&c, tool("v4-strip"));
                split_ws(args, &c);
                const char *cap = temp_sprintf("%s/cap.txt", base);
                run_cmd(w, cap, tmpd, &c);
                da_free(c);
                String_Builder got = {0};
                if (slurp(cap, &got, true)) sb_append_buf(&out, got.items, got.count);
                sb_free(got);
            } else if (strcmp(cmdname, "trunc") == 0) {
                char *file = args;
                while (*file && !isspace((unsigned char)*file)) file++;
                if (*file) *file++ = '\0';
                trim_in_place(&file);
                size_t size = (size_t)_atoi64(args);
                const char *p = temp_sprintf("%s/%s", w, file);
                String_Builder d = {0};
                if (slurp(p, &d, false)) {
                    while (d.count < size) sb_append(&d, '\0');
                    SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
                    write_entire_file(p, d.items, size);
                }
                sb_free(d);
            } else if (strcmp(cmdname, "cp") == 0) {
                char *to = args;
                while (*to && !isspace((unsigned char)*to)) to++;
                if (*to) *to++ = '\0';
                trim_in_place(&to);
                copy_file(temp_sprintf("%s/%s", w, args), temp_sprintf("%s/%s", w, to));
            } else if (strcmp(cmdname, "rm") == 0) {
                const char *p = temp_sprintf("%s/%s", w, args);
                SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(p);
            }
            sb_appendf(&out, "temp files left: %d\n", count_prefixed(tmpd, "stm"));
            strip_state(&out, w);
        }

        String_Builder want = {0};
        bool ok = slurp(temp_sprintf("tests/strip/expected/%s.txt", name), &want, true);
        drop_cr(&out);
        mask_modes(&want);
        ok = ok && same_bytes(&want, &out);
        if (!report(name, ok)) {
            fail = true;
            if (want.count) show_text_diff(&want, &out);
        }
        sb_free(want); sb_free(out); sb_free(store); da_free(lines);
        temp_rewind(mark);
    }
    da_free(scen);
    rm_tree(base);
    return !fail;
}

static bool check_dump(void) {
    const char *w = abs_path(W_CHECK "/dump");
    bool fail = false;

#define CHECK(label, cond) do { if (!report(label, (cond))) fail = true; } while (0)

    fresh_dir(w);
    copy_file("tests/dump/crash.s", temp_sprintf("%s/crash.s", w));
    {
        Cmd c = {0};
        cmd_append(&c, tool("v4-as"), "crash.s");
        run_cmd(w, NULL, w, &c);
    }
    const char *aout = temp_sprintf("%s/a.out", w);
    if (!file_exists(aout)) { fprintf(stderr, "assemble failed: crash.s\n"); return false; }

    {
        Cmd c = {0};
        cmd_append(&c, tool("v4win"), "-r", w, "./a.out");
        run_cmd(w, temp_sprintf("%s/run.err", w), w, &c);
    }
    String_Builder err = {0};
    CHECK("emulator-wrote-dump", slurp(temp_sprintf("%s/run.err", w), &err, true) &&
                                 contains(&err, "crash dump written"));
    sb_free(err);

    File_Paths names = {0};
    const char *dump = NULL;
    list_dir(w, &names);
    for (size_t i = 0; i < names.count && !dump; ++i)
        if (strncmp(names.items[i], "v4win-", 6) == 0 && name_ends(names.items[i], ".v4dump"))
            dump = temp_sprintf("%s/%s", w, names.items[i]);
    da_free(names);
    if (!dump) { printf("FAIL no dump file\n"); return false; }

    const char *info = tool("v4-dumpinfo");
    const char *cap = temp_sprintf("%s/cap.txt", w);
    {
        Cmd c = {0};
        cmd_append(&c, info, "-c", dump);
        CHECK("crc", run_cmd(w, NULL, w, &c) == 0);
    }
    String_Builder txt = {0};
    {
        Cmd c = {0};
        cmd_append(&c, info, "-a", dump);
        run_cmd(w, cap, w, &c);
        slurp(cap, &txt, true);
    }
    CHECK("signal",        contains(&txt, "SIGBUS"));
    CHECK("fault-address", contains(&txt, "fault addr  077777  odd address"));
    CHECK("faulting-inst", contains(&txt, "[012737 000042 077777]"));
    CHECK("registers",     contains(&txt, "r0 123456"));
    CHECK("break",         contains(&txt, "break       000300"));
    CHECK("backtrace",     contains(&txt, "#0  g(01234)"));
    sb_free(txt);

    {
        Cmd c = {0};
        cmd_append(&c, info, "-y", dump);
        run_cmd(w, cap, w, &c);
        String_Builder syms = {0};
        slurp(cap, &syms, true);
        CHECK("symbols", some_line_ends_with(&syms, " T _g"));
        sb_free(syms);
    }

    {
        const char *bad = temp_sprintf("%s/bad.v4dump", w);
        String_Builder d = {0};
        slurp(dump, &d, false);
        if (d.count > 300) d.items[300] = 1;
        write_entire_file(bad, d.items, d.count);
        sb_free(d);
        Cmd c = {0};
        cmd_append(&c, info, "-c", bad);
        CHECK("damage-detected", run_cmd(w, NULL, w, &c) != 0);
    }

    const char *exout = temp_sprintf("%s/ex.out", w);
    {
        Cmd c = {0};
        cmd_append(&c, info, "-x", "aout", "-o", exout, dump);
        run_cmd(w, NULL, w, &c);
        String_Builder a = {0}, b = {0};
        bool ok = slurp(aout, &a, false) && slurp(exout, &b, false) &&
                  a.count >= 88 && b.count >= 88 && memcmp(a.items + 16, b.items + 16, 72) == 0;
        CHECK("extract-text", ok);
        sb_free(a); sb_free(b);
    }
    {
        Cmd c = {0};
        cmd_append(&c, tool("v4-disasm"), exout);
        run_cmd(w, cap, w, &c);
        String_Builder d = {0};
        bool ok = slurp(cap, &d, true) && (d.count >= 3 && (memcmp(d.items, "_g:", 3) == 0 || contains(&d, "\n_g:")));
        CHECK("disassemble", ok);
        sb_free(d);
    }
    {
        const char *raw = temp_sprintf("%s/ex.raw", w);
        Cmd c = {0};
        cmd_append(&c, info, "-x", "raw", "-o", raw, dump);
        run_cmd(w, NULL, w, &c);
        String_Builder d = {0};
        CHECK("extract-raw", slurp(raw, &d, false) && d.count == 65536);
        sb_free(d);
    }
#undef CHECK
    rm_tree(w);
    return !fail;
}

static bool dis_check(void) {
    if (!file_exists("sys")) {
        nob_log(NOB_ERROR, "dis-check needs the V4 image in sys\\ (the same tree v4win uses as its root)");
        return false;
    }
    const char *py = getenv("PYTHON");
    Cmd c = {0};
    cmd_append(&c, py && *py ? py : "python", "tools/v4dis/roundtrip.py",
               "--v4dis", BIN "/v4-disasm.exe", "--emu", W_EXE,
               "--root", "sys", "--scan", "sys");
    return cmd_run(&c);
}


int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);
    shift(argv, argc);

    const char *v = getenv("V");
    verbose = v && strcmp(v, "1") == 0;

    bool do_clean = false, do_all = false, do_strip = false;
    bool do_check_as = false, do_check_cc = false, do_check_ld = false;
    bool do_check_ar = false, do_check_strip = false, do_check_dump = false;
    bool do_dis_check = false;
    Toolchain tc = {0};

    while (argc > 0) {
        const char *arg = shift(argv, argc);
        if (strcmp(arg, "clean") == 0) do_clean = true;
        else if (strcmp(arg, "all") == 0) do_all = true;
        else if (strcmp(arg, "debug") == 0) tc.debug = true;
        else if (strcmp(arg, "strip") == 0) do_strip = true;
        else if (strcmp(arg, "check-as") == 0) do_check_as = true;
        else if (strcmp(arg, "check-cc") == 0) do_check_cc = true;
        else if (strcmp(arg, "check-ld") == 0) do_check_ld = true;
        else if (strcmp(arg, "check-ar") == 0) do_check_ar = true;
        else if (strcmp(arg, "check-strip") == 0) do_check_strip = true;
        else if (strcmp(arg, "check-dump") == 0) do_check_dump = true;
        else if (strcmp(arg, "dis-check") == 0) do_dis_check = true;
        else if (strcmp(arg, "check") == 0) {
            do_check_as = do_check_cc = do_check_ld = do_check_ar = do_check_strip = do_check_dump = true;
        } else {
            nob_log(NOB_ERROR, "`%s` is not supported on windows (only: all, clean, debug, strip, "
                    "check, check-as, check-cc, check-ld, check-ar, check-strip, check-dump, dis-check)", arg);
            return 1;
        }
    }

    if (do_clean) {
        if (!clean_v4win()) return 1;
        if (!do_all && !tc.debug) return 0;
    }

    if (!make_dir(TMP)) return 1;
    if (!detect_toolchain(&tc)) return 1;
    if (!build_v4win(&tc)) return 1;

    if (do_strip && !tc.msvc_abi) {
        size_t n = ARRAY_LEN(w_tool_names) + ARRAY_LEN(w_extra_names);
        for (size_t i = 0; i < n; ++i) {
            const char *name = i < ARRAY_LEN(w_tool_names) ? w_tool_names[i]
                                                           : w_extra_names[i - ARRAY_LEN(w_tool_names)];
            const char *exe = temp_sprintf(BIN "/%s.exe", name);
            log_action("STRIP", exe);
            Cmd c = {0}; cmd_append(&c, "strip", exe);
            if (!cmd_run(&c)) return 1;
        }
    }

    bool any_check = do_check_as || do_check_cc || do_check_ld || do_check_ar ||
                     do_check_strip || do_check_dump || do_dis_check;
    if (any_check) {
        init_root_dir();
        if (!make_dir(W_CHECK)) return 1;
    }
    if (do_check_as)    { log_action("TEST", "check-as");    if (!check_as())      return 1; }
    if (do_check_cc)    { log_action("TEST", "check-cc");    if (!check_cc())      return 1; }
    if (do_check_ld)    { log_action("TEST", "check-ld");    if (!check_ld())      return 1; }
    if (do_check_ar)    { log_action("TEST", "check-ar");    if (!check_ar(&tc))   return 1; }
    if (do_check_strip) { log_action("TEST", "check-strip"); if (!check_strip())   return 1; }
    if (do_check_dump)  { log_action("TEST", "check-dump");  if (!check_dump())    return 1; }
    if (do_dis_check)   { log_action("TEST", "dis-check");   if (!dis_check())     return 1; }
    if (any_check) rm_tree(abs_path(W_CHECK));
    return 0;
}

#else // !_WIN32

static const char *cflags[] = {"-std=gnu11", "-O3", "-Wall", "-Wno-unused-result"};

#define EMU "tools/emulator"
#define EMU_LINUX EMU "/linux"
static const char *emulator_src[] = {
    EMU_LINUX"/main.c",     EMU_LINUX"/options.c",
    EMU_LINUX"/program.c",  EMU_LINUX"/script.c",
    EMU_LINUX"/filesystem.c", EMU_LINUX"/syscalls.c",
    EMU_LINUX"/signals.c",  EMU_LINUX"/image.c",
    EMU_LINUX"/host.c",     EMU_LINUX"/dump.c",
    EMU"/state.c",   EMU"/memory.c",   EMU"/loader.c",
    EMU"/fpu.c",     EMU"/cpu.c",      EMU"/trace.c",
    EMU"/symbols.c", EMU"/hooks.c"
};

static const char *pass0_src[]  = { C_SRC"/cc0.c", C_SRC"/cc0t.c", C_SRC"/ccrt.c" };
static const char *pass1_src[]  = { C_SRC"/cc1.c", C_SRC"/cc1t.c", C_SRC"/ccrt.c" };
static const char *tables_src[] = { BLD"/regtab.c", BLD"/efftab.c", BLD"/cctab.c", BLD"/sptab.c" };

static const char *as_src[]  = { S1_SRC"/as1.c", S1_SRC"/astab.c" };
static const char *as2_src[] = { S1_SRC"/as2.c", S1_SRC"/astab.c" };

static int is_not_ws_or_slash(int x) {
    return !isspace(x) && x != '\\';
}

static bool check_needs_rebuild(const char *obj, const char *d_file) {
    if (!file_exists(obj) || !file_exists(d_file)) return true;

    String_Builder sb = {0};
    if (!read_entire_file(d_file, &sb)) return true;

    String_View sv = sb_to_sv(sb);
    sv_chop_by_delim(&sv, ':');

    bool rebuild = false;
    while (sv.count > 0) {
        while (sv.count > 0 && (isspace(sv.data[0]) || sv.data[0] == '\\')) {
            sv_chop_left(&sv, 1);
        }
        if (sv.count == 0) break;

        String_View dep = sv_chop_while(&sv, is_not_ws_or_slash);
        
        if (dep.count > 0 && dep.data[dep.count - 1] == ':') {
            dep.count--;
        }

        if (dep.count > 0) {
            const char *dep_path = temp_sv_to_cstr(dep);
            if (needs_rebuild1(obj, dep_path) > 0) {
                rebuild = true;
                break;
            }
        }
    }
    sb_free(sb);
    return rebuild;
}

static bool compile_group(const char **srcs, size_t count, const char *obj_dir, const char *dep_dir, const char **incs, size_t incs_count, File_Paths *out_objs) {
    for (size_t i = 0; i < count; ++i) {
        const char *src = srcs[i];
        String_View name = sv_from_cstr(path_name(src));
        sv_chop_suffix(&name, sv_from_cstr(".c"));

        const char *obj = temp_sprintf("%s/"SV_Fmt".o", obj_dir, SV_Arg(name));
        const char *dep = temp_sprintf("%s/"SV_Fmt".d", dep_dir, SV_Arg(name));
        da_append(out_objs, obj);

        if (check_needs_rebuild(obj, dep)) {
            log_action("CC", obj);
            Cmd cmd = {0};
            cmd_append(&cmd, "cc");
            da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
            cmd_append(&cmd, "-MMD", "-MP", "-MF", dep, "-MT", obj);
            for (size_t j = 0; j < incs_count; ++j) cmd_append(&cmd, temp_sprintf("-I%s", incs[j]));
            cmd_append(&cmd, "-c", src, "-o", obj);
            
            if (!cmd_run(&cmd, .async = &procs)) return false;
        }
    }
    return true;
}

static bool compile_direct(const char *src, const char *bin, const char *dep, const char **extra_flags, size_t extra_flags_count, const char **incs, size_t incs_count) {
    if (!check_needs_rebuild(bin, dep)) return true;
    log_action("CC", bin);
    Cmd cmd = {0};
    cmd_append(&cmd, "cc");
    da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
    cmd_append(&cmd, "-MMD", "-MP", "-MF", dep, "-MT", bin);
    for(size_t i = 0; i < extra_flags_count; i++) cmd_append(&cmd, extra_flags[i]);
    for(size_t i = 0; i < incs_count; i++) cmd_append(&cmd, temp_sprintf("-I%s", incs[i]));
    cmd_append(&cmd, "-o", bin, src);
    return cmd_run(&cmd, .async = &procs);
}

static bool link_bin(const char *bin, const char **objs, size_t obj_count, bool math) {
    if (needs_rebuild(bin, objs, obj_count) <= 0) return true;
    log_action("LD", bin);
    Cmd cmd = {0};
    cmd_append(&cmd, "cc");
    da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
    cmd_append(&cmd, "-o", bin);
    da_append_many(&cmd, objs, obj_count);
    if (math) cmd_append(&cmd, "-lm");
    return cmd_run(&cmd, .async = &procs);
}

static bool probe_lib(const char *header, const char *body, const char *lib) {
    FILE *f = fopen(TMP"/probe.c", "w");
    if (!f) return false;
    fprintf(f, "%s\nint main(void) { %s }\n", header, body);
    fclose(f);
    Cmd cmd = {0};
    cmd_append(&cmd, "cc", "-o", TMP"/probe", TMP"/probe.c", lib);
    return nob_cmd_run(&cmd, .stdout_path = "/dev/null", .stderr_path = "/dev/null");
}

static bool build_installer(void) {
    const char *defs[8], *libs[8];
    size_t ndefs = 0, nlibs = 0;
    String_Builder stamp = {0};
    sb_append_cstr(&stamp, "v1");

    #define PROBE(label, header, body, lib, ...) do { \
        bool ok_ = probe_lib(header, body, lib); \
        printf("  CHECK   %-10s %s\n", label, ok_ ? "yes" : "no (using the fallback)"); \
        if (ok_) { const char *d_[] = {__VA_ARGS__}; \
            for (size_t i_ = 0; i_ < sizeof d_ / sizeof *d_; i_++) { defs[ndefs++] = d_[i_]; sb_append_cstr(&stamp, d_[i_]); } \
            libs[nlibs++] = lib; sb_append_cstr(&stamp, lib); } \
    } while (0)

    #define NCURSES_BODY "return initscr() == NULL;"
    if (probe_lib("#include <ncurses.h>", NCURSES_BODY, "-lncursesw")) {
        printf("  CHECK   %-10s yes (wide characters)\n", "ncurses");
        defs[ndefs++] = "-DV4_HAVE_NCURSES"; defs[ndefs++] = "-DV4_NCURSESW"; libs[nlibs++] = "-lncursesw";
        sb_append_cstr(&stamp, "ncursesw");
    } else if (probe_lib("#include <ncurses.h>", NCURSES_BODY, "-lncurses")) {
        printf("  CHECK   %-10s yes (no wide characters: ASCII glyphs only)\n", "ncurses");
        defs[ndefs++] = "-DV4_HAVE_NCURSES"; libs[nlibs++] = "-lncurses";
        sb_append_cstr(&stamp, "ncurses");
    } else {
        printf("  CHECK   %-10s no (using the plain-text UI)\n", "ncurses");
    }
    PROBE("libcurl",    "#include <curl/curl.h>", "curl_easy_cleanup(curl_easy_init()); return 0;", "-lcurl", "-DV4_HAVE_CURL");
    PROBE("libarchive", "#include <archive.h>\n#include <archive_entry.h>", "archive_read_free(archive_read_new()); return 0;", "-larchive", "-DV4_HAVE_LIBARCHIVE");
    PROBE("zlib",       "#include <zlib.h>", "return deflateEnd((z_streamp)0);", "-lz", "-DV4_HAVE_ZLIB");
    unlink(TMP"/probe.c"); unlink(TMP"/probe");

    const char *stamp_file = TMP"/v4linux-setup.cfg";
    String_Builder old = {0};
    if (!file_exists(stamp_file) || !read_entire_file(stamp_file, &old) || old.count != stamp.count || memcmp(old.items, stamp.items, stamp.count) != 0) {
        unlink(TMP"/v4linux-setup");
        write_entire_file(stamp_file, stamp.items, stamp.count);
    }
    sb_free(old); sb_free(stamp);

    const char *bin = TMP"/v4linux-setup", *dep = DEP"/bin/v4linux-setup.d";
    if (!make_dir(DEP"/bin")) return false;
    if (!check_needs_rebuild(bin, dep)) return true;
    log_action("CC", bin);
    Cmd cmd = {0};
    cmd_append(&cmd, "cc");
    da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
    cmd_append(&cmd, "-pthread", "-MMD", "-MP", "-MF", dep, "-MT", bin);
    for (size_t i = 0; i < ndefs; i++) cmd_append(&cmd, defs[i]);
    cmd_append(&cmd, "-o", bin, "tools/v4linux-setup.c");
    for (size_t i = 0; i < nlibs; i++) cmd_append(&cmd, libs[i]);
    return cmd_run(&cmd);
}

static bool build_all() {
    const char *dirs[] = { 
        TMP, BIN, BLD, OBJ, DEP, 
        OBJ"/emulator", DEP"/emulator", 
        OBJ"/s1", DEP"/s1", 
        OBJ"/c", DEP"/c", 
        OBJ"/bld", DEP"/bld",
        DEP"/bin"
    };
    for (size_t i = 0; i < ARRAY_LEN(dirs); ++i) {
        if (!make_dir(dirs[i])) return false;
    }

    if (check_needs_rebuild(BIN"/cvopt", DEP"/bin/cvopt.d")) {
        log_action("CC", BIN"/cvopt");
        Cmd cmd = {0};
        cmd_append(&cmd, "cc");
        da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
        cmd_append(&cmd, "-MMD", "-MP", "-MF", DEP"/bin/cvopt.d", "-MT", BIN"/cvopt");
        cmd_append(&cmd, "-o", BIN"/cvopt", C_SRC"/cvopt.c");
        if (!cmd_run(&cmd)) return false;
    }

    const char *tabs[] = {"regtab", "efftab", "cctab", "sptab"};
    for (size_t i = 0; i < ARRAY_LEN(tabs); ++i) {
        const char *src = temp_sprintf("tables/%s.s", tabs[i]);
        const char *dst = temp_sprintf(BLD"/%s.c", tabs[i]);
        
        const char *deps[] = {src, BIN"/cvopt"};
        if (needs_rebuild(dst, deps, 2) > 0) {
            log_action("CVOPT", dst);
            Cmd cmd = {0};
            cmd_append(&cmd, BIN"/cvopt", src, dst);
            if (!cmd_run(&cmd, .async = &procs)) return false;
        }
    }
    if (!procs_flush(&procs)) return false;

    File_Paths pass0_objs = {0}, pass1_objs = {0}, as_objs = {0}, as2_objs = {0}, emulator_objs = {0};
    
    const char *c_incs[]   = { C_SRC };
    const char *s1_incs[]  = { "src" };
    const char *emu_incs[] = { EMU, EMU_LINUX, "tools/common" };

    if (!compile_group(pass0_src, ARRAY_LEN(pass0_src), OBJ"/c", DEP"/c", c_incs, 1, &pass0_objs)) return false;
    if (!compile_group(pass1_src, ARRAY_LEN(pass1_src), OBJ"/c", DEP"/c", c_incs, 1, &pass1_objs)) return false;
    if (!compile_group(tables_src, ARRAY_LEN(tables_src), OBJ"/bld", DEP"/bld", c_incs, 1, &pass1_objs)) return false;
    if (!compile_group(as_src, ARRAY_LEN(as_src), OBJ"/s1", DEP"/s1", s1_incs, 1, &as_objs)) return false;
    if (!compile_group(as2_src, ARRAY_LEN(as2_src), OBJ"/s1", DEP"/s1", s1_incs, 1, &as2_objs)) return false;
    if (!compile_group(emulator_src, ARRAY_LEN(emulator_src), OBJ"/emulator", DEP"/emulator", emu_incs, 3, &emulator_objs)) return false;

    const char *no_fmt_trunc[] = { "-Wno-format-truncation" };
    const char *dumpinfo_incs[] = { "tools/common" };

    if (!compile_direct(S1_SRC"/ar.c", BIN"/ar", DEP"/bin/ar.d", no_fmt_trunc, 1, NULL, 0)) return false;
    if (!compile_direct(S1_SRC"/ld.c", BIN"/ld", DEP"/bin/ld.d", NULL, 0, NULL, 0)) return false;
    if (!compile_direct(C_SRC"/cc11.c", BIN"/cc11", DEP"/bin/cc11.d", no_fmt_trunc, 1, NULL, 0)) return false;
    if (!compile_direct(S1_SRC"/strip.c", BIN"/strip", DEP"/bin/strip.d", no_fmt_trunc, 1, NULL, 0)) return false;
    if (!compile_direct("tools/v4dis/v4dis.c", BIN"/v4dis", DEP"/bin/v4dis.d", NULL, 0, NULL, 0)) return false;
    if (!compile_direct(S1_SRC"/tp.c", BIN"/tp", DEP"/bin/tp.d", NULL, 0, NULL, 0)) return false;
    if (!compile_direct("tools/dumpinfo/dumpinfo.c", BIN"/dumpinfo", DEP"/bin/dumpinfo.d", NULL, 0, dumpinfo_incs, 1)) return false;
    if (!compile_direct(V4RUN "/linux.c", BIN"/v4linux-dispatch", DEP"/bin/v4linux-dispatch.d", NULL, 0, NULL, 0)) return false;

    if (!procs_flush(&procs)) return false; 

    if (!link_bin(BIN"/as", as_objs.items, as_objs.count, false)) return false;
    if (!link_bin(BIN"/as2", as2_objs.items, as2_objs.count, false)) return false;
    if (!link_bin(BIN"/cc0", pass0_objs.items, pass0_objs.count, true)) return false;
    if (!link_bin(BIN"/cc1", pass1_objs.items, pass1_objs.count, true)) return false;
    if (!link_bin(BIN"/v4linux", emulator_objs.items, emulator_objs.count, true)) return false;

    if (!procs_flush(&procs)) return false; 

    return true;
}

const char *check_as_sh =
    "fail=0; r=$PWD; t=$(mktemp -d); "
    "for f in tests/as/src/*.s; do "
        "n=$(basename $f .s); "
        "rm -rf $t/w; mkdir -p $t/w; cp $f $t/w/in.s; "
        "(cd $t/w && TMPDIR=$t/w \"$r/"BIN"/as\" in.s >out.txt 2>&1); "
        "ok=1; "
        "if [ -f tests/as/expected/$n.out ]; then "
            "cmp -s $t/w/a.out tests/as/expected/$n.out || ok=0; "
        "else [ ! -f $t/w/a.out ] || ok=0; fi; "
        "cmp -s $t/w/out.txt tests/as/expected/$n.err || ok=0; "
        "if [ $ok = 1 ]; then echo \"ok $n\"; else echo \"FAIL $n\"; fail=1; fi; "
    "done; rm -rf $t; exit $fail";

const char *check_cc_sh =
    "fail=0; r=$PWD; t=$(mktemp -d); "
    "for f in tests/cc/src/*.c; do "
        "n=$(basename $f .c); cp $f $t/$n.c; "
        "(cd $t && \"$r/"BIN"/cc11\" -S $n.c >/dev/null 2>&1); "
        "if cmp -s $t/$n.s tests/cc/expected/$n.s; then "
            "echo \"ok $n\"; "
        "else echo \"FAIL $n\"; fail=1; fi; "
    "done; rm -rf $t; exit $fail";


int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);
    shift(argv, argc);

    const char *v = getenv("V");
    verbose = v && strcmp(v, "1") == 0;

    bool do_clean = false, do_strip = false, do_install = false, do_uninstall = false;
    bool do_check_as = false, do_check_cc = false, do_check_ld = false;
    bool do_check_ar = false, do_check_strip = false, do_check_dump = false;
    bool do_dis_check = false;

    while (argc > 0) {
        const char *arg = shift(argv, argc);
        if (strcmp(arg, "clean") == 0) do_clean = true;
        else if (strcmp(arg, "strip") == 0) do_strip = true;
        else if (strcmp(arg, "install") == 0) do_install = true;
        else if (strcmp(arg, "uninstall") == 0) do_uninstall = true;
        else if (strcmp(arg, "check-as") == 0) do_check_as = true;
        else if (strcmp(arg, "check-cc") == 0) do_check_cc = true;
        else if (strcmp(arg, "check-ld") == 0) do_check_ld = true;
        else if (strcmp(arg, "check-ar") == 0) do_check_ar = true;
        else if (strcmp(arg, "check-strip") == 0) do_check_strip = true;
        else if (strcmp(arg, "check-dump") == 0) do_check_dump = true;
        else if (strcmp(arg, "dis-check") == 0) do_dis_check = true;
        else if (strcmp(arg, "check") == 0) {
            do_check_as = do_check_cc = do_check_ld = do_check_ar = do_check_strip = do_check_dump = true;
        }
    }

    if (do_clean) {
        log_action("CLEAN", TMP " " BIN);
        Cmd rm = {0}; cmd_append(&rm, "rm", "-rf", TMP, BIN);
        return cmd_run(&rm) ? 0 : 1;
    }
    if (do_uninstall) {
        log_action("UNINSTALL", "");
        Cmd c = {0}; cmd_append(&c, "./tools/v4linux-uninstall.sh", "--purge-all");
        return cmd_run(&c) ? 0 : 1;
    }

    if (!build_all()) return 1;

    if (do_strip) {
        const char *strip_targets[] = {
            BIN"/as", BIN"/as2", BIN"/ld", BIN"/ar", BIN"/strip", BIN"/tp",
            BIN"/cc0", BIN"/cc1", BIN"/cc11", BIN"/v4linux",
            BIN"/v4linux-dispatch", BIN"/v4dis", BIN"/dumpinfo"
        };
        for (size_t i = 0; i < ARRAY_LEN(strip_targets); ++i) {
            log_action("STRIP", strip_targets[i]);
            Cmd c = {0}; cmd_append(&c, "strip", strip_targets[i]);
            if (!cmd_run(&c, .async = &procs)) return 1;
        }
        if (!procs_flush(&procs)) return 1;
    }

    if (do_install) {
        if (!build_installer()) return 1;
        log_action("INSTALL", BIN);
        Cmd c = {0}; cmd_append(&c, TMP"/v4linux-setup", BIN);
        if (!cmd_run(&c)) return 1;
    }

    if (do_check_as) {
        log_action("TEST", "check-as");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", check_as_sh);
        if (!cmd_run(&c)) return 1;
    }
    if (do_check_cc) {
        log_action("TEST", "check-cc");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", check_cc_sh);
        if (!cmd_run(&c)) return 1;
    }
    if (do_check_ld) {
        log_action("TEST", "check-ld");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", "BIN=\"$PWD/"BIN"\" sh tests/ld/run.sh check");
        if (!cmd_run(&c)) return 1;
    }
    if (do_check_ar) {
        log_action("TEST", "check-ar");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", "BIN=\"$PWD/"BIN"\" sh tests/ar/run.sh check");
        if (!cmd_run(&c)) return 1;
    }
    if (do_check_strip) {
        log_action("TEST", "check-strip");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", "BIN=\"$PWD/"BIN"\" sh tests/strip/run.sh check");
        if (!cmd_run(&c)) return 1;
    }
    if (do_check_dump) {
        log_action("TEST", "check-dump");
        Cmd c = {0}; cmd_append(&c, "sh", "-c", "BIN=\"$PWD/"BIN"\" sh tests/dump/run.sh");
        if (!cmd_run(&c)) return 1;
    }
    if (do_dis_check) {
        log_action("TEST", "dis-check");
        Cmd c = {0}; cmd_append(&c, "python3", "tools/v4dis/roundtrip.py", "--v4dis", BIN"/v4dis", "--emu", BIN"/v4linux", "--root", "v4", "--scan", "v4");
        if (!cmd_run(&c)) return 1;
    }

    return 0;
}

#endif // _WIN32