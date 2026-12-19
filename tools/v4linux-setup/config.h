#define STOCK_URL   "https://danielm.pages.dev/useful/unix_v4.tar.xz"
#define SYMBOLS_URL "https://danielm.pages.dev/useful/unix_v4_debug.tar.xz"
#define STOCK_MIRROR_URL   "https://dmcguire.pages.dev/useful/unix_v4.tar.xz"
#define SYMBOLS_MIRROR_URL "https://dmcguire.pages.dev/useful/unix_v4_debug.tar.xz"

#define V4_DEST       "/opt/v4/sys"
#define PDP11_DEST    "/opt/v4/bin"
#define MAN_DEST      "/opt/v4/man"
#define MAN_LINK_ROOT "/usr/local/share/man"
#define MAN_MANIFEST  MAN_DEST "/uninstall.conf"
#define MAGIC_DEST    "/etc/magic"
#define MAGIC_BEGIN   "# BEGIN v4linux managed v4dump.magic"
#define MAGIC_END     "# END v4linux managed v4dump.magic"
#define DISPATCH_DEST "/usr/local/libexec/v4linux-dispatch"
#define GUEST_ROOT    "/var/run/v4"
#define HOST_MOUNT    GUEST_ROOT "/host"
#define HOME_MOUNT    GUEST_ROOT "/home"
#define TMP_MOUNT     GUEST_ROOT "/tmp"
#define STATE_DIR     "/var/run/v4-overlay"
#define HOST_STAGING  "/var/run/v4-host-staging"
#define BINFMT_DIR    "/proc/sys/fs/binfmt_misc"
#define BINFMT_MARKER "/run/v4-binfmt-mounted-by-v4linux"
#define RUNTIME_SCRIPT PDP11_DEST "/v4linux-runtime"
#define SERVICE_FILE  "/etc/systemd/system/v4linux.service"
#define SERVICE_NAME  "v4linux.service"
#define LOG_FILE      "/var/log/v4linux-setup.log"

static const char *const BINFMT_NAMES[] = {"v4linux-aout-0407", "v4linux-aout-0410"};
static const char *const REQUIRED_TOOLS[] = {"as", "as2", "cc0", "cc1", "cc11", "ar",
                                             "ld", "tp", "strip", "v4dis", "dumpinfo"};
#define NTOOLS ((int)(sizeof REQUIRED_TOOLS / sizeof *REQUIRED_TOOLS))

static const char RUNTIME_TEMPLATE[] =
#include "../v4linux-runtime.inc"
    ;

static const char SERVICE_TEMPLATE[] =
    "[Unit]\n"
    "Description=PDP-11 Unix v4 Persistence\n"
    "After=local-fs.target\n"
    "\n"
    "[Service]\n"
    "Type=oneshot\n"
    "RemainAfterExit=yes\n"
    "ExecStart=@RUNTIME_SCRIPT@\n"
    "ExecStop=/bin/umount -R @GUEST_ROOT@\n"
    "\n"
    "[Install]\n"
    "WantedBy=multi-user.target\n";
