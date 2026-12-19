static int plain_menu(const char *title, const char *subtitle, const char *const *labels,
                      const char *const *descs, int n, int def) {
    printf("\n%s\n", title);
    if (subtitle && *subtitle) printf("  %s\n", subtitle);
    for (int i = 0; i < n; i++) {
        printf("  %d - %s", i + 1, labels[i]);
        if (descs && descs[i] && *descs[i]) printf("  (%s)", descs[i]);
        putchar('\n');
    }
    for (int attempt = 0; attempt < 3; attempt++) {
        printf("Selection [1-%d, default %d]: ", n, def + 1);
        fflush(stdout);
        char *line = NULL;
        size_t cap = 0;
        ssize_t got = getline(&line, &cap, stdin);
        if (got < 0 || g_cancel) { free(line); putchar('\n'); return -1; }
        char *p = line;
        while (isspace((unsigned char)*p)) p++;
        size_t len = strlen(p);
        while (len && isspace((unsigned char)p[len - 1])) p[--len] = 0;
        if (!*p) { free(line); return def; }
        bool digits = true;
        for (char *q = p; *q; q++) if (!isdigit((unsigned char)*q)) digits = false;
        if (digits && strlen(p) < 6 && atoi(p) >= 1 && atoi(p) <= n) { int r = atoi(p) - 1; free(line); return r; }
        free(line);
        puts("  Not a valid choice.");
    }
    return -1;
}

static int menu(const char *title, const char *subtitle, const char *const *labels,
                const char *const *descs, int n, int def) {
    if (UI.mode == UI_CURSES) return cu_menu(title, subtitle, labels, descs, n, def);
    return plain_menu(title, subtitle, labels, descs, n, def);
}
