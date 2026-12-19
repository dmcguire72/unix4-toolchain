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
