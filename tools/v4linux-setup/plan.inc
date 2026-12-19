static int make_plan(const Args *args, bool interactive, const char *destdir, Plan **out) {
    Plan *plan = calloc(1, sizeof *plan);
    plan->bin_dir = xstrdup(args->bin_dir);
    plan->kind = KIND_LOCAL;
    *out = NULL;

    if (args->root) {
        if (is_url(args->root)) {
            plan->kind = KIND_URL;
            plan->url = xstrdup(args->root);
            plan->download = true;
        } else {
            plan->local_root = path_abspath(args->root);
        }
    } else {
        const char *variant = args->variant;
        if (!variant) {
            if (interactive) {
                const char *labels[] = {"Stock", "With symbols", "Cancel"};
                const char *descs[] = {"The original, unmodified Fourth Edition image.",
                                       "Same system rebuilt with symbols: readable stack traces and accurate time hooks.", ""};
                int c = menu("Emulator -- Filesystem",
                             "The emulator needs a Unix Fourth Edition system image. It will be downloaded now.",
                             labels, descs, 3, 0);
                if (c < 0 || c == 2) { free(plan); return E_OK; }
                variant = c == 0 ? "stock" : "symbols";
            } else if (args->yes) {
                variant = "stock";
            } else {
                return fail("no Unix v4 root specified. Pass a directory or URL as the second argument, "
                            "or use --variant stock|symbols (or --yes for stock).");
            }
        }
        plan->kind = KIND_CACHE;
        plan->variant = xstrdup(variant);
        plan->url = xstrdup(!strcmp(variant, "stock") ? STOCK_URL : SYMBOLS_URL);
        plan->mirror_url = xstrdup(!strcmp(variant, "stock") ? STOCK_MIRROR_URL : SYMBOLS_MIRROR_URL);
        char *base = path_abspath(args->cache_dir);
        plan->cache_dir = path_join(base, variant);
        free(base);
        plan->download = true;

        bool nonempty = false;
        DIR *d = isdir(plan->cache_dir) ? opendir(plan->cache_dir) : NULL;
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { nonempty = true; break; }
            closedir(d);
        }
        if (nonempty) {
            if (!args->redownload && (args->no_redownload || args->yes || !interactive)) {
                plan->download = false;
            } else {
                char *rel = path_relpath(plan->cache_dir);
                char *shown = starts_with(rel, "..") ? plan->cache_dir : rel;
                char *title = xasprintf("emulator -- '%s' already exists", shown);
                const char *labels[] = {"Use the existing copy", "Download it again", "Cancel"};
                int c = menu(title, "A copy of this Unix v4 image was downloaded earlier.", labels, NULL, 3, 0);
                free(title); free(rel);
                if (c < 0 || c == 2) { free(plan); return E_OK; }
                plan->download = c == 1;
            }
            if (!plan->download) plan->local_root = xstrdup(plan->cache_dir);
        }
    }

    if (!destdir[0] && !args->dry_run && (is_mountpoint(GUEST_ROOT) || is_mountpoint(HOST_STAGING))) {
        if (args->yes) {
            plan->replace_active = true;
        } else if (interactive) {
            const char *labels[] = {"Replace the running installation", "Cancel"};
            int c = menu("v4linux is already installed",
                         GUEST_ROOT " is mounted. Replacing it stops the service and unmounts the guest "
                         "environment first. Guest changes stored in the overlay are kept.",
                         labels, NULL, 2, 0);
            if (c != 0) { free(plan); return E_OK; }
            plan->replace_active = true;
        } else {
            return fail(GUEST_ROOT " is already mounted. Re-run with --yes to replace it, "
                                   "or run 'sudo v4-uninstall' first.");
        }
    }
    *out = plan;
    return E_OK;
}

static char *plan_label(const Plan *p) {
    if (p->kind == KIND_CACHE) return xasprintf("Unix v4 (%s)", p->variant);
    if (p->kind == KIND_URL) return xstrdup("Unix v4 (custom URL)");
    return xstrdup("Unix v4 (local directory)");
}
