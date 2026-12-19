static bool strip_fixtures(const char *d, const char *scratch) {
    static const char *only[] = { "m", "f", "g" };
    static const struct { const char *name, *opt; } progs[] = {
        {"prog", NULL}, {"progn", "-n"}, {"progr", "-r"}, {"progs", "-s"}, {"progx", "-x"},
    };

    if (!assemble_ld_objects(scratch, d, only, ARRAY_LEN(only))) return false;
    for (size_t i = 0; i < ARRAY_LEN(progs); ++i) {
        Cmd c = {0};
        cmd_append(&c, tool("v4-ld"));
        if (progs[i].opt) cmd_append(&c, progs[i].opt);
        cmd_append(&c, "m.o", "f.o");
        run_cmd(d, NULL, d, &c);
        const char *ao = temp_sprintf("%s/a.out", d);
        if (!file_exists(ao)) { fprintf(stderr, "link failed for %s\n", progs[i].name); return false; }
        if (!nob_rename(ao, temp_sprintf("%s/%s", d, progs[i].name))) return false;
    }
    {
        static const char text[] = "not an object file at all, just text.\n";
        write_entire_file(temp_sprintf("%s/text.txt", d), text, sizeof text - 1);
    }
    write_entire_file(temp_sprintf("%s/empty", d), "", 0);
    write_entire_file(temp_sprintf("%s/two", d), "\007\001", 2);
    write_head(temp_sprintf("%s/prog", d), temp_sprintf("%s/hdronly", d), 16);
    return true;
}

static void strip_state(String_Builder *out, const char *w) {
    size_t mark = temp_save();
    File_Paths names = {0};
    list_dir(w, &names);
    for (size_t i = 0; i < names.count; ++i) {
        const char *full = temp_sprintf("%s/%s", w, names.items[i]);
        if (is_dir(full)) continue;
        sb_appendf(out, "%s - ", names.items[i]);
        append_cksum(out, full);
        sb_append(out, '\n');
    }
    da_free(names);
    temp_rewind(mark);
}

static bool check_strip(void) {
    const char *base = abs_path(W_CHECK "/strip");
    const char *w = temp_sprintf("%s/w", base);
    const char *tmpd = temp_sprintf("%s/tmp", base);
    const char *scratch = temp_sprintf("%s/as", base);
    bool fail = false;

    rm_tree(base);
    if (!mkdir_if_not_exists(base)) return false;

    File_Paths scen = {0};
    if (!list_dir("tests/strip/scenarios", &scen)) return false;
    for (size_t s = 0; s < scen.count; ++s) {
        if (!name_ends(scen.items[s], ".txt")) continue;
        size_t mark = temp_save();
        char *name = temp_strdup(scen.items[s]);
        name[strlen(name) - 4] = '\0';

        fresh_dir(w);
        fresh_dir(tmpd);
        if (!strip_fixtures(w, scratch)) return false;

        String_Builder out = {0}, store = {0};
        Lines lines = {0};
        if (!read_lines(temp_sprintf("tests/strip/scenarios/%s.txt", name), &lines, &store)) return false;

        for (size_t i = 0; i < lines.count; ++i) {
            char *args, *rest = lines.items[i];
            while (*rest && isspace((unsigned char)*rest)) rest++;
            if (!*rest) continue;
            char *cmdname = rest;
            while (*rest && !isspace((unsigned char)*rest)) rest++;
            if (*rest) *rest++ = '\0';
            args = rest;
            trim_in_place(&args);
            sb_appendf(&out, "$ %s %s\n", cmdname, args);

            if (strcmp(cmdname, "strip") == 0) {
                Cmd c = {0};
                cmd_append(&c, tool("v4-strip"));
                split_ws(args, &c);
                const char *cap = temp_sprintf("%s/cap.txt", base);
                run_cmd(w, cap, tmpd, &c);
                da_free(c);
                String_Builder got = {0};
                if (slurp(cap, &got, true)) sb_append_buf(&out, got.items, got.count);
                sb_free(got);
            } else if (strcmp(cmdname, "trunc") == 0) {
                char *file = args;
                while (*file && !isspace((unsigned char)*file)) file++;
                if (*file) *file++ = '\0';
                trim_in_place(&file);
                size_t size = (size_t)_atoi64(args);
                const char *p = temp_sprintf("%s/%s", w, file);
                String_Builder d = {0};
                if (slurp(p, &d, false)) {
                    while (d.count < size) sb_append(&d, '\0');
                    SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
                    write_entire_file(p, d.items, size);
                }
                sb_free(d);
            } else if (strcmp(cmdname, "cp") == 0) {
                char *to = args;
                while (*to && !isspace((unsigned char)*to)) to++;
                if (*to) *to++ = '\0';
                trim_in_place(&to);
                copy_file(temp_sprintf("%s/%s", w, args), temp_sprintf("%s/%s", w, to));
            } else if (strcmp(cmdname, "rm") == 0) {
                const char *p = temp_sprintf("%s/%s", w, args);
                SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
                DeleteFileA(p);
            }
            sb_appendf(&out, "temp files left: %d\n", count_prefixed(tmpd, "stm"));
            strip_state(&out, w);
        }

        String_Builder want = {0};
        bool ok = slurp(temp_sprintf("tests/strip/expected/%s.txt", name), &want, true);
        drop_cr(&out);
        mask_modes(&want);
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
