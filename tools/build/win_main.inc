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
