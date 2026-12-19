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
