static bool assemble_to(const char *src_s, const char *name, const char *workdir, const char *out_obj) {
    if (!fresh_dir(workdir)) return false;
    if (!copy_file(src_s, temp_sprintf("%s/%s.s", workdir, name))) return false;
    Cmd c = {0};
    cmd_append(&c, tool("v4-as"), temp_sprintf("%s.s", name));
    run_cmd(workdir, NULL, workdir, &c);
    const char *ao = temp_sprintf("%s/a.out", workdir);
    if (!file_exists(ao)) {
        fprintf(stderr, "assemble failed: %s.s\n", name);
        return false;
    }

    SetFileAttributesA(out_obj, FILE_ATTRIBUTE_NORMAL);
    DeleteFileA(out_obj);
    return nob_rename(ao, out_obj);
}

static bool write_head(const char *from, const char *to, size_t n) {
    String_Builder sb = {0};
    if (!slurp(from, &sb, false)) return false;
    bool ok = write_entire_file(to, sb.items, sb.count < n ? sb.count : n);
    sb_free(sb);
    return ok;
}

static bool copy_dir_files(const char *from, const char *to) {
    File_Paths names = {0};
    bool ok = list_dir(from, &names);
    for (size_t i = 0; ok && i < names.count; ++i) {
        const char *p = temp_sprintf("%s/%s", from, names.items[i]);
        if (is_dir(p)) continue;
        ok = copy_file(p, temp_sprintf("%s/%s", to, names.items[i]));
    }
    da_free(names);
    return ok;
}

static bool assemble_ld_objects(const char *scratch, const char *dest, const char **only, size_t nonly) {
    File_Paths names = {0};
    bool ok = list_dir("tests/ld/src", &names);
    for (size_t i = 0; ok && i < names.count; ++i) {
        if (!name_ends(names.items[i], ".s")) continue;
        size_t mark = temp_save();
        char *n = temp_strdup(names.items[i]);
        n[strlen(n) - 2] = '\0';
        bool want = nonly == 0;
        for (size_t k = 0; k < nonly; ++k) if (strcmp(only[k], n) == 0) want = true;
        if (want)
            ok = assemble_to(temp_sprintf("tests/ld/src/%s.s", n), n, scratch,
                             temp_sprintf("%s/%s.o", dest, n));
        temp_rewind(mark);
    }
    da_free(names);
    return ok;
}
