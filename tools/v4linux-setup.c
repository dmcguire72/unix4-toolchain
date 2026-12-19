#include "v4linux-setup/sys.h"
#include "v4linux-setup/config.h"
#include "v4linux-setup/util.inc"
#include "v4linux-setup/ui_core.inc"
#include "v4linux-setup/ui_plain.inc"
#include "v4linux-setup/progress.inc"
#include "v4linux-setup/ui_curses.inc"
#include "v4linux-setup/ui_menu.inc"
#include "v4linux-setup/process.inc"
#include "v4linux-setup/context.inc"
#include "v4linux-setup/plan.inc"
#include "v4linux-setup/fsops.inc"
#include "v4linux-setup/step_preflight.inc"
#include "v4linux-setup/step_download.inc"
#include "v4linux-setup/step_extract.inc"
#include "v4linux-setup/step_install.inc"
#include "v4linux-setup/step_system.inc"
#include "v4linux-setup/run.inc"
#include "v4linux-setup/cli.inc"

int main(int argc, char **argv) {
    setlocale(LC_ALL, "");
    Args args;
    int rc = parse_args(argc, argv, &args);
    if (rc) return rc;

    struct sigaction sa = {0};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    I.a = args;
    I.destdir = args.destdir ? path_realpath(args.destdir) : xstrdup("");
    I.dry = args.dry_run;
    I.is_root = geteuid() == 0;
    I.here = find_tools_dir();
    I.activating = !(I.destdir[0] || I.dry);

    bool tty = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
    bool interactive = tty && !args.yes;
    const char *term = getenv("TERM");
    UI.verbose = args.verbose;
    UI.tty = isatty(STDOUT_FILENO) && !(term && !strcmp(term, "dumb"));
    UI.uni = terminal_is_utf8();
    UI.mode = UI_PLAIN;
    if (cu_usable(args.plain || args.verbose) && cu_init()) UI.mode = UI_CURSES;

    M.title = "v4linux - installer";
    Plan *plan = NULL;
    if (make_plan(&args, interactive, I.destdir, &plan) != E_OK) {
        cu_end();
        fprintf(stderr, "v4linux-setup: %s\n", g_err);
        return 1;
    }
    if (!plan) {
        cu_end();
        puts("Nothing installed.");
        return 0;
    }
    I.plan = *plan;
    free(plan);

    char *parent = path_dirname(path_abspath(args.bin_dir));
    M.subtitle = xasprintf(UI.uni ? "%s  \xe2\x86\x92  /opt/v4%s%s%s" : "%s  ->  /opt/v4%s%s%s", parent,
                           I.destdir[0] ? "  (staged in " : "", I.destdir, I.destdir[0] ? ")" : "");
    free(parent);

    M.t0 = now_mono();
    build_steps();
    open_log(args.dry_run, I.destdir[0] != 0);
    if (UI.mode == UI_CURSES) cu_run();
    else execute();
    cu_end();
    if (UI.mode == UI_PLAIN) ui_close_line();

    format_result();
    if (M.logfile && strcmp(M.result, "ok") != 0) printf("\n  Full log: %s\n", LOG_FILE);
    return !strcmp(M.result, "ok") ? 0 : !strcmp(M.result, "cancelled") ? 130 : 1;
}
