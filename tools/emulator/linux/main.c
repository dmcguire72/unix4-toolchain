#include "pdp11.h"
#include "jail.h"

#include <stdio.h>
#include <limits.h>
#include <string.h>
#include <errno.h>

#include "options.h"
#include "filesystem.h"
#include "program.h"

static void run_program(void)
{
    panel_start();
    setjmp(trap_jb);
    panel_mode = PANEL_USER;
    run_cpu();
}

int main(int argc, char **argv)
{
    int arg_index;
    const char *guest_chdir = NULL;
    static char abs_root[PATH_MAX];
    char initial_prog[PATH_MAX * 2];

    panel_init();
    init_fdtab();
    signals_init();
    syscalls_init();

    if (parse_args(argc, argv, &arg_index, &guest_chdir) != 0)
        return 2;

    if (resolve_root(abs_root, sizeof abs_root) != 0)
        return 2;

    if (!host_enabled) {
        if (root[0] == '\0') {
            fprintf(stderr, "v4linux: -r root is required without --host\n");
            return 2;
        }
        if (jail_init() != 0) {
            fprintf(stderr, "v4linux: cannot isolate guest: %s\n\n"
                "(needs openat2, Linux 5.6+, and /proc)", strerror(errno));
            return 2;
        }
    } else {
        resolve_program(argv[arg_index], initial_prog,
                        sizeof initial_prog);
    }

    if (setup_working_directory(guest_chdir) != 0)
        return 2;

    if (!host_enabled)
        resolve_program(argv[arg_index], initial_prog,
                        sizeof initial_prog);

    int load_res = load_program(initial_prog, argc - arg_index, argv + arg_index);
    jail_release();
    
    if (load_res == 0) {
        if (trace & TR_SYS)
            tr_line("--- loaded %s (argc=%d) ---", initial_prog, argc - arg_index);
        run_program();
    } else if (load_res == -2) {
        if (trace & TR_SYS)
            tr_line("v4linux: %s is not a PDP-11 binary, handing off to host", initial_prog);
        
        char **host_argv = &argv[arg_index];
        
        int err = exec_host_program(initial_prog, host_argv);
        fprintf(stderr, "v4linux: host execution failed: %s\n", strerror(err));
        return 2;
    } else {
        fprintf(stderr, "v4linux: cannot load %s\n", initial_prog);
        return 2;
    }
    
    return 0;
}