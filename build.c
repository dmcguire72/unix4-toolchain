// usage (linux):
// $ cc build.c -o build
// $ ./build [all|strip|clean]...
//
// usage (windows):
// > gcc build.c -o build.exe          (mingw gcc)
// > clang build.c -o build.exe        (mingw clang, or msvc clang)
// > clang-cl build.c
// > cl build.c
// > build [all|clean|debug|strip|check|check-as|check-cc|check-ld|check-ar
//          |check-strip|check-dump|dis-check]...
//
// this will rebuild itself if the source file is changed 
// after the first build (given this files name is not changed)

#ifdef _WIN32
#  if defined(__clang__) && defined(_MSC_VER) && !defined(_ISO_VOLATILE)
#    define HOST_CC "clang-cl"
#    define HOST_CC_IS_CL_STYLE
#  elif defined(__clang__)
#    define HOST_CC "clang"
#  elif defined(__GNUC__)
#    define HOST_CC "gcc"
#  elif defined(_MSC_VER)
#    define HOST_CC "cl"
#    define HOST_CC_IS_CL_STYLE
#  else
#    error "unsupported compiler: use gcc, clang, clang-cl or cl"
#  endif
#  ifdef HOST_CC_IS_CL_STYLE
#    define NOB_REBUILD_URSELF(binary_path, source_path) HOST_CC, "/nologo", \
         nob_temp_sprintf("/Fe:%s", (binary_path)), nob_temp_sprintf("/Fo%s.obj", (binary_path)), source_path
#  else
#    define NOB_REBUILD_URSELF(binary_path, source_path) HOST_CC, "-o", binary_path, source_path
#  endif
#endif

#define NOB_IMPLEMENTATION
#define NOB_NO_ECHO
#define NOBDEF static inline
#include "tools/nob.h"

#define BUILD_PARTS_COMMON "tools/build/common.inc"
#ifdef _WIN32
#  define BUILD_PARTS BUILD_PARTS_COMMON, \
        "tools/build/win_toolchain.inc", \
        "tools/build/win_v4win.inc", \
        "tools/build/win_check_fs.inc", \
        "tools/build/win_check_compare.inc", \
        "tools/build/win_check_fixtures.inc", \
        "tools/build/win_check_as_cc.inc", \
        "tools/build/win_check_ld.inc", \
        "tools/build/win_check_ar.inc", \
        "tools/build/win_check_strip.inc", \
        "tools/build/win_check_dump.inc", \
        "tools/build/win_main.inc"
#else
#  define BUILD_PARTS BUILD_PARTS_COMMON, \
        "tools/build/linux_compile.inc", \
        "tools/build/linux_installer.inc", \
        "tools/build/linux_build.inc", \
        "tools/build/linux_main.inc"
#endif

static void rebuild_self(int argc, char **argv) {
    GO_REBUILD_URSELF_PLUS(argc, argv, BUILD_PARTS);
}

#include "tools/build/common.inc"

#ifdef _WIN32

#include "tools/build/win_toolchain.inc"
#include "tools/build/win_v4win.inc"
#include "tools/build/win_check_fs.inc"
#include "tools/build/win_check_compare.inc"
#include "tools/build/win_check_fixtures.inc"
#include "tools/build/win_check_as_cc.inc"
#include "tools/build/win_check_ld.inc"
#include "tools/build/win_check_ar.inc"
#include "tools/build/win_check_strip.inc"
#include "tools/build/win_check_dump.inc"
#include "tools/build/win_main.inc"

#else // !_WIN32

#include "tools/build/linux_compile.inc"
#include "tools/build/linux_installer.inc"
#include "tools/build/linux_build.inc"
#include "tools/build/linux_main.inc"

#endif // _WIN32
