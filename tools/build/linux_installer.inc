static bool build_installer(void) {
    const char *defs[8], *libs[8];
    size_t ndefs = 0, nlibs = 0;
    String_Builder stamp = {0};
    sb_append_cstr(&stamp, "v1");

    #define PROBE(label, header, body, lib, ...) do { \
        bool ok_ = probe_lib(header, body, lib); \
        printf("  CHECK   %-10s %s\n", label, ok_ ? "yes" : "no (using the fallback)"); \
        if (ok_) { const char *d_[] = {__VA_ARGS__}; \
            for (size_t i_ = 0; i_ < sizeof d_ / sizeof *d_; i_++) { defs[ndefs++] = d_[i_]; sb_append_cstr(&stamp, d_[i_]); } \
            libs[nlibs++] = lib; sb_append_cstr(&stamp, lib); } \
    } while (0)

    #define NCURSES_BODY "return initscr() == NULL;"
    if (probe_lib("#include <ncurses.h>", NCURSES_BODY, "-lncursesw")) {
        printf("  CHECK   %-10s yes (wide characters)\n", "ncurses");
        defs[ndefs++] = "-DV4_HAVE_NCURSES"; defs[ndefs++] = "-DV4_NCURSESW"; libs[nlibs++] = "-lncursesw";
        sb_append_cstr(&stamp, "ncursesw");
    } else if (probe_lib("#include <ncurses.h>", NCURSES_BODY, "-lncurses")) {
        printf("  CHECK   %-10s yes (no wide characters: ASCII glyphs only)\n", "ncurses");
        defs[ndefs++] = "-DV4_HAVE_NCURSES"; libs[nlibs++] = "-lncurses";
        sb_append_cstr(&stamp, "ncurses");
    } else {
        printf("  CHECK   %-10s no (using the plain-text UI)\n", "ncurses");
    }
    PROBE("libcurl",    "#include <curl/curl.h>", "curl_easy_cleanup(curl_easy_init()); return 0;", "-lcurl", "-DV4_HAVE_CURL");
    PROBE("libarchive", "#include <archive.h>\n#include <archive_entry.h>", "archive_read_free(archive_read_new()); return 0;", "-larchive", "-DV4_HAVE_LIBARCHIVE");
    PROBE("zlib",       "#include <zlib.h>", "return deflateEnd((z_streamp)0);", "-lz", "-DV4_HAVE_ZLIB");
    unlink(TMP"/probe.c"); unlink(TMP"/probe");

    const char *stamp_file = TMP"/v4linux-setup.cfg";
    String_Builder old = {0};
    if (!file_exists(stamp_file) || !read_entire_file(stamp_file, &old) || old.count != stamp.count || memcmp(old.items, stamp.items, stamp.count) != 0) {
        unlink(TMP"/v4linux-setup");
        write_entire_file(stamp_file, stamp.items, stamp.count);
    }
    sb_free(old); sb_free(stamp);

    const char *bin = TMP"/v4linux-setup", *dep = DEP"/bin/v4linux-setup.d";
    if (!make_dir(DEP"/bin")) return false;
    if (!check_needs_rebuild(bin, dep)) return true;
    log_action("CC", bin);
    Cmd cmd = {0};
    cmd_append(&cmd, "cc");
    da_append_many(&cmd, cflags, ARRAY_LEN(cflags));
    cmd_append(&cmd, "-pthread", "-MMD", "-MP", "-MF", dep, "-MT", bin);
    for (size_t i = 0; i < ndefs; i++) cmd_append(&cmd, defs[i]);
    cmd_append(&cmd, "-o", bin, "tools/v4linux-setup.c");
    for (size_t i = 0; i < nlibs; i++) cmd_append(&cmd, libs[i]);
    return cmd_run(&cmd);
}
