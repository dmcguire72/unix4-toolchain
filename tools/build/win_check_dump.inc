static bool check_dump(void) {
    const char *w = abs_path(W_CHECK "/dump");
    bool fail = false;

#define CHECK(label, cond) do { if (!report(label, (cond))) fail = true; } while (0)

    fresh_dir(w);
    copy_file("tests/dump/crash.s", temp_sprintf("%s/crash.s", w));
    {
        Cmd c = {0};
        cmd_append(&c, tool("v4-as"), "crash.s");
        run_cmd(w, NULL, w, &c);
    }
    const char *aout = temp_sprintf("%s/a.out", w);
    if (!file_exists(aout)) { fprintf(stderr, "assemble failed: crash.s\n"); return false; }

    {
        Cmd c = {0};
        cmd_append(&c, tool("v4win"), "-r", w, "./a.out");
        run_cmd(w, temp_sprintf("%s/run.err", w), w, &c);
    }
    String_Builder err = {0};
    CHECK("emulator-wrote-dump", slurp(temp_sprintf("%s/run.err", w), &err, true) &&
                                 contains(&err, "crash dump written"));
    sb_free(err);

    File_Paths names = {0};
    const char *dump = NULL;
    list_dir(w, &names);
    for (size_t i = 0; i < names.count && !dump; ++i)
        if (strncmp(names.items[i], "v4win-", 6) == 0 && name_ends(names.items[i], ".v4dump"))
            dump = temp_sprintf("%s/%s", w, names.items[i]);
    da_free(names);
    if (!dump) { printf("FAIL no dump file\n"); return false; }

    const char *info = tool("v4-dumpinfo");
    const char *cap = temp_sprintf("%s/cap.txt", w);
    {
        Cmd c = {0};
        cmd_append(&c, info, "-c", dump);
        CHECK("crc", run_cmd(w, NULL, w, &c) == 0);
    }
    String_Builder txt = {0};
    {
        Cmd c = {0};
        cmd_append(&c, info, "-a", dump);
        run_cmd(w, cap, w, &c);
        slurp(cap, &txt, true);
    }
    CHECK("signal",        contains(&txt, "SIGBUS"));
    CHECK("fault-address", contains(&txt, "fault addr  077777  odd address"));
    CHECK("faulting-inst", contains(&txt, "[012737 000042 077777]"));
    CHECK("registers",     contains(&txt, "r0 123456"));
    CHECK("break",         contains(&txt, "break       000300"));
    CHECK("backtrace",     contains(&txt, "#0  g(01234)"));
    sb_free(txt);

    {
        Cmd c = {0};
        cmd_append(&c, info, "-y", dump);
        run_cmd(w, cap, w, &c);
        String_Builder syms = {0};
        slurp(cap, &syms, true);
        CHECK("symbols", some_line_ends_with(&syms, " T _g"));
        sb_free(syms);
    }

    {
        const char *bad = temp_sprintf("%s/bad.v4dump", w);
        String_Builder d = {0};
        slurp(dump, &d, false);
        if (d.count > 300) d.items[300] = 1;
        write_entire_file(bad, d.items, d.count);
        sb_free(d);
        Cmd c = {0};
        cmd_append(&c, info, "-c", bad);
        CHECK("damage-detected", run_cmd(w, NULL, w, &c) != 0);
    }

    const char *exout = temp_sprintf("%s/ex.out", w);
    {
        Cmd c = {0};
        cmd_append(&c, info, "-x", "aout", "-o", exout, dump);
        run_cmd(w, NULL, w, &c);
        String_Builder a = {0}, b = {0};
        bool ok = slurp(aout, &a, false) && slurp(exout, &b, false) &&
                  a.count >= 88 && b.count >= 88 && memcmp(a.items + 16, b.items + 16, 72) == 0;
        CHECK("extract-text", ok);
        sb_free(a); sb_free(b);
    }
    {
        Cmd c = {0};
        cmd_append(&c, tool("v4-disasm"), exout);
        run_cmd(w, cap, w, &c);
        String_Builder d = {0};
        bool ok = slurp(cap, &d, true) && (d.count >= 3 && (memcmp(d.items, "_g:", 3) == 0 || contains(&d, "\n_g:")));
        CHECK("disassemble", ok);
        sb_free(d);
    }
    {
        const char *raw = temp_sprintf("%s/ex.raw", w);
        Cmd c = {0};
        cmd_append(&c, info, "-x", "raw", "-o", raw, dump);
        run_cmd(w, NULL, w, &c);
        String_Builder d = {0};
        CHECK("extract-raw", slurp(raw, &d, false) && d.count == 65536);
        sb_free(d);
    }
#undef CHECK
    rm_tree(w);
    return !fail;
}

static bool dis_check(void) {
    if (!file_exists("sys")) {
        nob_log(NOB_ERROR, "dis-check needs the V4 image in sys\\ (the same tree v4win uses as its root)");
        return false;
    }
    const char *py = getenv("PYTHON");
    Cmd c = {0};
    cmd_append(&c, py && *py ? py : "python", "tools/v4dis/roundtrip.py",
               "--v4dis", BIN "/v4-disasm.exe", "--emu", W_EXE,
               "--root", "sys", "--scan", "sys");
    return cmd_run(&c);
}
