static const char *cflags[] = {"-std=gnu11", "-O3", "-Wall", "-Wno-unused-result"};

#define EMU "tools/emulator"
#define EMU_LINUX EMU "/linux"
static const char *emulator_src[] = {
    EMU_LINUX"/main.c",       EMU_LINUX"/options.c",
    EMU_LINUX"/program.c",    EMU_LINUX"/script.c",
    EMU_LINUX"/filesystem.c", EMU_LINUX"/syscalls.c",
    EMU_LINUX"/signals.c",    EMU_LINUX"/image.c",
    EMU_LINUX"/host.c",       EMU_LINUX"/dump.c",
    EMU_LINUX"/jail.c",
    EMU"/state.c",   EMU"/memory.c",   EMU"/loader.c",
    EMU"/fpu.c",     EMU"/cpu.c",      EMU"/trace.c",
    EMU"/symbols.c", EMU"/hooks.c",
    EMU"/panel.c",   EMU"/throttle.c"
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
