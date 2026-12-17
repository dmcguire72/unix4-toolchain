// usage (linux):
// $ cc build.c -o build
// $ ./build [all|strip|clean]...
//
// usage (windows):
// > gcc build.c -o build.exe          (mingw gcc)
// > clang build.c -o build.exe        (mingw clang, or msvc clang)
// > clang-cl build.c
// > cl build.c
// > build [all|clean|debug|strip]...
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

static const char *win_src[] = {
    EMU"/cpu.c",    EMU"/fpu.c",    EMU"/hooks.c",   EMU"/loader.c",
    EMU"/memory.c", EMU"/state.c",  EMU"/symbols.c", EMU"/trace.c",
    EMU_WIN32"/host.c",    EMU_WIN32"/image.c",   EMU_WIN32"/filesystem.c",
    EMU_WIN32"/main.c",    EMU_WIN32"/path.c",    EMU_WIN32"/process.c",
    EMU_WIN32"/signals.c", EMU_WIN32"/syscalls.c"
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

    cmd_append(cmd, "-I" EMU, "-I" EMU_WIN32, "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00");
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
                       bool shell32, bool async) {
    File_Paths deps = {0};
    da_append_many(&deps, srcs, nsrcs);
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

    Cmd cmd = {0};
    cmd_append(&cmd, tc->cc);
    append_cflags(&cmd, tc);
    if (inc) cmd_append(&cmd, temp_sprintf("-I%s", inc));
    if (!tc->cl_style) cmd_append(&cmd, "-Wno-implicit-fallthrough");
    da_append_many(&cmd, srcs, nsrcs);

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

static bool build_toolchain(const Toolchain *tc, bool force) {
    if (!make_dir(BLD)) return false;

    #define TOOL(exe, inc, shell32, async, ...) do { \
        const char *s_[] = { __VA_ARGS__ }; \
        if (!build_tool(tc, force, s_, ARRAY_LEN(s_), BIN "/v4-" exe ".exe", inc, shell32, async)) return false; \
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
        !append_headers(EMU_WIN32, &headers)) return false;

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

    const char *rc = EMU_WIN32 "/v4win.rc";
    const char *res = tc->msvc_abi
        ? W_OBJ "/v4win.res"
        : W_OBJ "/v4win.res.o";

    int rebuild = force ? 1 : needs_rebuild1(res, rc);
    if (rebuild < 0) return false;

    if (rebuild) {
        log_action("RC", res);
        Cmd cmd = {0};

        if (tc->msvc_abi) {
            const char *env = getenv("RC");
            cmd_append(&cmd, env && *env ? env : "rc",
                       "/nologo", "/I", EMU_WIN32, "/fo", res, rc);
        } else {
            cmd_append(&cmd, find_windres(tc->cc),
                       "-I", EMU_WIN32, rc, "-O", "coff", "-o", res);
        }

        if (!cmd_run(&cmd, .async = &procs)) return false;
    }

    if (!procs_flush(&procs)) return false;
    da_append(&objs, res);

    rebuild = force ? 1 : needs_rebuild(W_EXE, objs.items, objs.count);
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
    const char *run_src[] = { "tools/v4run/launcher.c" };

    if (!build_tool(tc, force, dis_src, 1, W_DIS, NULL, false, false))
        return false;
    if (!build_tool(tc, force, run_src, 1, W_RUN, NULL, true, false))
        return false;
    if (!build_toolchain(tc, force)) return false;

    return write_entire_file(W_STAMP, stamp.items, stamp.count);
}

static bool clean_v4win(void) {
    log_action("CLEAN", BIN "/*.exe " W_OBJ " " W_TOOLS " " BLD);
    if (!remove_dir_files(W_OBJ) || !remove_dir_files(W_TOOLS) || !remove_dir_files(BLD)) return false;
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

int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);
    shift(argv, argc);

    const char *v = getenv("V");
    verbose = v && strcmp(v, "1") == 0;

    bool do_clean = false, do_all = false, do_strip = false;
    Toolchain tc = {0};

    while (argc > 0) {
        const char *arg = shift(argv, argc);
        if (strcmp(arg, "clean") == 0) do_clean = true;
        else if (strcmp(arg, "all") == 0) do_all = true;
        else if (strcmp(arg, "debug") == 0) tc.debug = true;
        else if (strcmp(arg, "strip") == 0) do_strip = true;
        else {
            nob_log(NOB_ERROR, "`%s` is not supported on windows (only: all, clean, debug, strip)", arg);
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
        for (size_t i = 0; i < ARRAY_LEN(w_tool_names); ++i) {
            const char *exe = temp_sprintf(BIN "/%s.exe", w_tool_names[i]);
            log_action("STRIP", exe);
            Cmd c = {0}; cmd_append(&c, "strip", exe);
            if (!cmd_run(&c)) return 1;
        }
    }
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
    if (!compile_direct(EMU_LINUX"/v4linux-dispatch.c", BIN"/v4linux-dispatch", DEP"/bin/v4linux-dispatch.d", NULL, 0, NULL, 0)) return false;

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