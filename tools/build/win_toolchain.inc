#define EMU "tools/emulator"
#define EMU_WIN32 EMU "/win32"
#define W_OBJ OBJ "/v4win"
#define W_EXE BIN "/v4win.exe"
#define W_DIS BIN "/v4-disasm.exe"
#define W_RUN BIN "/v4run.exe"
#define W_STAMP W_OBJ "/build.cfg"
#define W_CORE_RC EMU_WIN32 "/emu.rc"
#define W_RUN_RC LAUNCHER "/launcher.rc"

static const char *win_src[] = {
    EMU"/cpu.c",    EMU"/fpu.c",    EMU"/hooks.c",   EMU"/loader.c",
    EMU"/memory.c", EMU"/panel.c",   EMU"/state.c",  EMU"/symbols.c", EMU"/trace.c",
    EMU"/throttle.c",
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
        else           cmd_append(cmd, "/O2", "/MT", "/GL", "/DNDEBUG");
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
