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
    if (!compile_direct(LAUNCHER "/linux.c", BIN"/v4linux-dispatch", DEP"/bin/v4linux-dispatch.d", NULL, 0, NULL, 0)) return false;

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
