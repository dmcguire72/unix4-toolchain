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
