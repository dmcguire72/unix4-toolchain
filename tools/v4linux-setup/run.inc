typedef int (*StepFn)(Out *);

static int run_step(const char *key, StepFn fn) {
    int idx = step_index(key);
    int rc = tick();
    if (rc) return rc;
    m_begin(idx);
    Out o = {DONE, ""};
    rc = fn(&o);
    if (rc == E_CANCEL) m_end(WARN, "cancelled");
    else if (rc) m_end(FAILED, "");
    else m_end(o.status, o.note);
    return rc;
}

static void rollback(void) {
    if (I.undo_deactivate) {
        I.undo_deactivate = false;
        m_log("rolling back: unmount guest environment");
        deactivate();
    }
}

static void cleanup(void) {
    for (size_t i = 0; i < I.temp.n; i++) rm_rf(I.temp.v[i]);
    sl_free(&I.temp);
}

static void build_summary(void) {
    if (I.dry) { m_summary("Mode", "dry run - nothing was changed"); return; }
    m_summary("Emulator", "%s/v4linux", PDP11_DEST);
    m_summary("Unix v4 root", "%s  (%s)", V4_DEST, I.plan.variant ? I.plan.variant : "custom");
    m_summary("Toolchain", "v4-cc  v4-as  v4-ld  v4-ar  v4-strip  v4-disasm  v4-dumpinfo");
    m_summary("Man pages", "%d pages", I.man_count);
    if (I.activating) {
        m_summary("Guest root", "%s   (/host = host /, /home = host /home, /tmp = tmpfs)", GUEST_ROOT);
        m_summary("Persistence", "%s", I.systemd ? SERVICE_NAME " enabled" : "none (no systemd)");
    } else {
        m_summary("Staged in", "%s", I.destdir[0] ? I.destdir : "(dry run)");
    }
    if (M.logfile) m_summary("Log", "%s", LOG_FILE);
    M.footer[M.nfooter++] = xstrdup("Try it:    /opt/v4/sys/bin/sh or v4-cc example/hello.c");
    M.footer[M.nfooter++] = xstrdup("Remove it: sudo v4-uninstall [--purge-all]");
}

static void execute(void) {
    static const struct { const char *key; StepFn fn; } head[] = {{"preflight", s_preflight}};
    static const struct { const char *key; StepFn fn; } mid[] = {{"root", s_root}, {"bin", s_bin}, {"man", s_man},
                                                                 {"magic", s_magic}, {"service", s_service}};
    int rc = run_step(head[0].key, head[0].fn);
    if (!rc && I.plan.replace_active) rc = run_step("stop_old", s_stop_old);
    if (!rc && I.plan.download) {
        rc = run_step("download", s_download);
        if (!rc) rc = run_step("extract", s_extract);
    }
    for (size_t i = 0; i < sizeof mid / sizeof *mid && !rc; i++) rc = run_step(mid[i].key, mid[i].fn);
    const char *why = I.dry ? "dry run" : "staged install (--destdir)";
    if (!rc) {
        if (I.activating) rc = run_step("activate", s_activate);
        else m_skip(step_index("activate"), why);
    }
    if (!rc) {
        if (I.activating) rc = run_step("verify", s_verify);
        else m_skip(step_index("verify"), why);
    }
    if (!rc) {
        I.undo_deactivate = false;
        build_summary();
        m_finish("ok", NULL);
    } else if (rc == E_CANCEL) {
        rollback();
        m_finish("cancelled", NULL);
    } else {
        rollback();
        m_finish("failed", g_err);
    }
    cleanup();
}

static void build_steps(void) {
    add_step("preflight", "Check system and inputs", 1);
    if (I.plan.replace_active) add_step("stop_old", "Stop running guest environment", 1);
    if (I.plan.download) {
        char *label = plan_label(&I.plan);
        add_step("download", xasprintf("Download %s", label), 8);
        add_step("extract", "Extract archive", 5);
        free(label);
    }
    add_step("root", "Install Unix v4 root", 4);
    add_step("bin", "Install emulator and toolchain", 2);
    add_step("man", "Install manual pages", 1);
    add_step("magic", "Register v4dump file type", 1);
    add_step("service", "Write service files", 1);
    add_step("activate", "Mount guest and register binfmt", 3);
    add_step("verify", "Verify installation", 1);
}
