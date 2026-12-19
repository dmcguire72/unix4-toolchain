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
