static void drop_cr(String_Builder *sb) {
    size_t o = 0;
    for (size_t i = 0; i < sb->count; ++i)
        if (sb->items[i] != '\r') sb->items[o++] = sb->items[i];
    sb->count = o;
}

static bool slurp(const char *path, String_Builder *sb, bool text) {
    if (!file_exists(path)) return false;
    if (!read_entire_file(path, sb)) return false;
    if (text) drop_cr(sb);
    return true;
}

static bool same_bytes(const String_Builder *a, const String_Builder *b) {
    return a->count == b->count && (a->count == 0 || memcmp(a->items, b->items, a->count) == 0);
}

static bool files_equal(const char *a, const char *b, bool text) {
    String_Builder x = {0}, y = {0};
    bool ok = slurp(a, &x, text) && slurp(b, &y, text) && same_bytes(&x, &y);
    sb_free(x);
    sb_free(y);
    return ok;
}

static void show_text_diff(const String_Builder *want, const String_Builder *got) {
    size_t pw = 0, pg = 0, shown = 0;
    for (int line = 1; (pw < want->count || pg < got->count) && shown < 5; ++line) {
        size_t ew = pw, eg = pg;
        while (ew < want->count && want->items[ew] != '\n') ew++;
        while (eg < got->count && got->items[eg] != '\n') eg++;
        if (ew - pw != eg - pg || memcmp(want->items + pw, got->items + pg, ew - pw) != 0) {
            printf("    line %d:\n      expected: %.*s\n      got:      %.*s\n",
                   line, (int)(ew - pw), want->items + pw, (int)(eg - pg), got->items + pg);
            shown++;
        }
        pw = ew < want->count ? ew + 1 : ew;
        pg = eg < got->count ? eg + 1 : eg;
    }
}

static bool all_chars(const char *s, size_t n, const char *set) {
    if (n == 0) return false;
    for (size_t i = 0; i < n; ++i) if (!strchr(set, s[i])) return false;
    return true;
}

static void mask_modes(String_Builder *sb) {
    String_Builder o = {0};
    size_t i = 0;
    while (i < sb->count) {
        size_t e = i;
        while (e < sb->count && sb->items[e] != '\n') e++;
        const char *l = sb->items + i;
        size_t n = e - i, t[4], k = 0, p = 0;
        bool state = false;
        t[0] = 0;
        for (p = 0; p <= n && k < 4; ++p) {
            if (p == n || l[p] == ' ') { t[k++] = p; }
        }
        if (k == 4 && memchr(l, ' ', n) && t[3] == n) {
            size_t b1 = t[0] + 1, b2 = t[1] + 1, b3 = t[2] + 1;
            state = t[0] > 0 && all_chars(l + b1, t[1] - b1, "01234567") &&
                    t[1] - b1 >= 3 && t[1] - b1 <= 4 &&
                    all_chars(l + b2, t[2] - b2, "0123456789") &&
                    all_chars(l + b3, t[3] - b3, "0123456789");
        }
        if (state) {
            sb_append_buf(&o, l, t[0]);
            sb_append_cstr(&o, " -");
            sb_append_buf(&o, l + t[1], n - t[1]);
        } else {
            sb_append_buf(&o, l, n);
        }
        if (e < sb->count) sb_append(&o, '\n');
        i = e + 1;
    }
    sb_free(*sb);
    *sb = o;
}

static uint32_t cksum_tab[256];

static void cksum_init(void) {
    if (cksum_tab[1]) return;
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i << 24;
        for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
        cksum_tab[i] = c;
    }
}

static void cksum_of(const String_Builder *sb, uint32_t *crc_out, size_t *len_out) {
    uint32_t crc = 0;
    cksum_init();
    for (size_t i = 0; i < sb->count; ++i)
        crc = (crc << 8) ^ cksum_tab[((crc >> 24) ^ (unsigned char)sb->items[i]) & 0xff];
    for (size_t n = sb->count; n; n >>= 8)
        crc = (crc << 8) ^ cksum_tab[((crc >> 24) ^ (n & 0xff)) & 0xff];
    *crc_out = ~crc;
    *len_out = sb->count;
}

static bool append_cksum(String_Builder *out, const char *path) {
    String_Builder data = {0};
    uint32_t crc;
    size_t len;
    if (!slurp(path, &data, false)) return false;
    cksum_of(&data, &crc, &len);
    sb_appendf(out, "%lu %lu", (unsigned long)crc, (unsigned long)len);
    sb_free(data);
    return true;
}

static void trim_in_place(char **sp) {
    char *s = *sp;
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    *sp = s;
}

static void split_ws(char *s, Cmd *out) {
    while (*s) {
        while (*s && isspace((unsigned char)*s)) s++;
        if (!*s) break;
        da_append(out, s);
        while (*s && !isspace((unsigned char)*s)) s++;
        if (*s) *s++ = '\0';
    }
}

typedef struct { char **items; size_t count, capacity; } Lines;

static bool read_lines(const char *path, Lines *ls, String_Builder *store) {
    if (!slurp(path, store, true)) {
        nob_log(NOB_ERROR, "cannot read %s", path);
        return false;
    }
    sb_append_null(store);
    char *p = store->items;
    while (*p) {
        char *e = strchr(p, '\n');
        if (e) *e = '\0';
        da_append(ls, p);
        if (!e) break;
        p = e + 1;
    }
    return true;
}

static bool contains(const String_Builder *sb, const char *needle) {
    size_t n = strlen(needle);
    if (n == 0) return true;
    for (size_t i = 0; i + n <= sb->count; ++i)
        if (memcmp(sb->items + i, needle, n) == 0) return true;
    return false;
}

static bool some_line_ends_with(const String_Builder *sb, const char *suffix) {
    size_t n = strlen(suffix), i = 0;
    while (i < sb->count) {
        size_t e = i;
        while (e < sb->count && sb->items[e] != '\n') e++;
        if (e - i >= n && memcmp(sb->items + e - n, suffix, n) == 0) return true;
        i = e + 1;
    }
    return false;
}

static bool report(const char *name, bool ok) {
    printf("%s %s\n", ok ? "ok" : "FAIL", name);
    return ok;
}

static bool name_ends(const char *name, const char *ext) {
    return path_ends_with(name, ext);
}
