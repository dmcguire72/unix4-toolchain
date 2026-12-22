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
    const char *run_src[] = { LAUNCHER "/win32.c" };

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
