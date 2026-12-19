static void usage(FILE *f) {
    fputs("usage: v4linux-setup [-h] [--variant {stock,symbols}] [--cache-dir DIR]\n"
          "                    [--redownload | --no-redownload] [-y] [--plain] [-v]\n"
          "                    [--dry-run] [--destdir DIR]\n"
          "                    BIN_DIR [ROOT]\n", f);
}

static void help(void) {
    usage(stdout);
    fputs("\nInstall the v4linux emulator, PDP-11 toolchain and a Unix v4 root.\n\n"
          "positional arguments:\n"
          "  BIN_DIR               bin directory produced by './build' (contains v4linux)\n"
          "  ROOT                  extracted Unix v4 root directory, or a URL to a .tar.xz of one\n\n"
          "options:\n"
          "  -h, --help            show this help message and exit\n"
          "  --variant {stock,symbols}\n"
          "                        download this Unix v4 image without asking\n"
          "  --cache-dir DIR       where downloaded images are kept (default: ./.v4)\n"
          "  --redownload          download again even if a copy exists\n"
          "  --no-redownload       reuse an existing download\n"
          "  -y, --yes             never prompt: stock image, reuse existing download, replace\n"
          "                        active install\n"
          "  --plain               plain text output instead of the full-screen UI\n"
          "                        (-v/--verbose implies --plain)\n"
          "  -v, --verbose         show every command and its output\n"
          "  --dry-run             check inputs and show the steps; change nothing\n"
          "  --destdir DIR         stage files under DIR for packaging (no mounts, service or\n"
          "                        binfmt changes)\n\n"
          "With no ROOT and no --variant, an interactive menu offers to download Unix v4.\n"
          "Helper files are looked up in $V4_TOOLS_DIR, ../tools or . relative to this program.\n", stdout);
}

static int arg_error(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static int arg_error(const char *fmt, ...) {
    usage(stderr);
    fputs("v4linux-setup: error: ", stderr);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    return 2;
}

static int parse_args(int argc, char **argv, Args *a) {
    enum { O_VARIANT = 256, O_CACHE, O_REDL, O_NOREDL, O_PLAIN, O_DRY, O_DESTDIR };
    static const struct option longopts[] = {
        {"help", no_argument, 0, 'h'},          {"variant", required_argument, 0, O_VARIANT},
        {"cache-dir", required_argument, 0, O_CACHE}, {"redownload", no_argument, 0, O_REDL},
        {"no-redownload", no_argument, 0, O_NOREDL},  {"yes", no_argument, 0, 'y'},
        {"plain", no_argument, 0, O_PLAIN},     {"verbose", no_argument, 0, 'v'},
        {"dry-run", no_argument, 0, O_DRY},     {"destdir", required_argument, 0, O_DESTDIR},
        {0, 0, 0, 0}};
    memset(a, 0, sizeof *a);
    a->cache_dir = ".v4";
    opterr = 0;
    int c;
    while ((c = getopt_long(argc, argv, "hyv", longopts, NULL)) != -1) {
        switch (c) {
        case 'h': help(); exit(0);
        case 'y': a->yes = true; break;
        case 'v': a->verbose = true; break;
        case O_PLAIN: a->plain = true; break;
        case O_DRY: a->dry_run = true; break;
        case O_DESTDIR: a->destdir = optarg; break;
        case O_CACHE: a->cache_dir = optarg; break;
        case O_REDL:
            if (a->no_redownload) return arg_error("argument --redownload: not allowed with argument --no-redownload");
            a->redownload = true; break;
        case O_NOREDL:
            if (a->redownload) return arg_error("argument --no-redownload: not allowed with argument --redownload");
            a->no_redownload = true; break;
        case O_VARIANT:
            if (strcmp(optarg, "stock") && strcmp(optarg, "symbols"))
                return arg_error("argument --variant: invalid choice: '%s' (choose from 'stock', 'symbols')", optarg);
            a->variant = optarg; break;
        default:
            if (optopt) return arg_error("unrecognized or incomplete option: -%c", optopt);
            return arg_error("unrecognized or incomplete option: %s", argv[optind - 1]);
        }
    }
    int npos = argc - optind;
    if (npos < 1) return arg_error("the following arguments are required: BIN_DIR");
    if (npos > 2) return arg_error("unrecognized arguments: %s", argv[optind + 2]);
    a->bin_dir = argv[optind];
    if (npos == 2) a->root = argv[optind + 1];
    return 0;
}

static char *find_tools_dir(void) {
    const char *env = getenv("V4_TOOLS_DIR");
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    SL cand = {0};
    if (env && *env) sl_push(&cand, xstrdup(env));
    if (n > 0) {
        exe[n] = 0;
        char *dir = path_dirname(exe);
        sl_push(&cand, path_join(dir, "../tools"));
        sl_push(&cand, xstrdup(dir));
        free(dir);
    }
    sl_push(&cand, xstrdup("tools"));
    char *found = NULL;
    for (size_t i = 0; i < cand.n && !found; i++) {
        char *probe = path_join(cand.v[i], "v4linux-uninstall.sh");
        if (isfile(probe)) found = path_realpath(cand.v[i]);
        free(probe);
    }
    if (!found) found = xstrdup(cand.n ? cand.v[0] : ".");
    sl_free(&cand);
    return found;
}

static void open_log(bool dry, bool staged) {
    if (dry || staged) return;
    char *dir = path_dirname(LOG_FILE);
    mkdir_p(dir, 0755);
    free(dir);
    M.logfile = fopen(LOG_FILE, "a");
    if (M.logfile) {
        char stamp[32];
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tm);
        fprintf(M.logfile, "\n==== v4linux-setup %s ====\n", stamp);
        fflush(M.logfile);
    }
}
