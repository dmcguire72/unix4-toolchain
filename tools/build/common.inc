#define USR "usr"
#define BIN "bin"
#define TMP "tmp"
#define C_SRC USR "/c"
#define S1_SRC USR "/source/s1"
#define BLD TMP "/build"
#define OBJ TMP "/obj"
#define DEP TMP "/deps"
#define LAUNCHER "tools/emulauncher"

static bool verbose = false;

static void echo_cmd(Cmd cmd) {
    if (!verbose) return;
    String_Builder sb = {0};
    cmd_render(cmd, &sb);
    sb_append_null(&sb);
    puts(sb.items);
    fflush(stdout);
    sb_free(sb);
}

#undef cmd_run
#define cmd_run(cmd, ...) (echo_cmd(*(cmd)), nob_cmd_run(cmd, ##__VA_ARGS__))

static Procs procs = {0};

static void log_action(const char *action, const char *target) {
    if (!verbose) printf("  %-7s %s\n", action, target);
}

static bool make_dir(const char *path) {
    if (!file_exists(path)) {
        log_action("MKDIR", path);
        if (verbose) printf("mkdir %s\n", path);
        return mkdir_if_not_exists(path);
    }
    return true;
}
