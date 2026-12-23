# Modern Unix Fourth Edition Toolchain (PDP-11)

## Preface

This projects provides the Unix 4 Toolchain ported to modern Windows and GNU/Linux (all but the C compiler optimization pass is complete!) and a working userspace translation layer and emulator (v4linux/v4win).

## Table of contents

- [Building](#building)
  - [Linux](#linux)
  - [Windows](#windows)
- [Installation](#installation)
  - [Linux Installation](#linux-installation)
    - [Dependencies](#dependencies)
      - [Minimal](#minimal)
      - [Full](#full)
    - [Using the Installer](#using-the-installer)
    - [Uninstall](#uninstall)
  - [Windows Installation](#windows-installation)
- [A. CC](#a-cc)
  - [A. cc11](#a-cc11)
    - [CC Options](#cc-options)
  - [B. Pass 0](#b-pass-0)
    - [CC0 Options](#cc0-options)
  - [C. Pass 1](#c-pass-1)
    - [CC1 Options](#cc1-options)
  - [D. cvopt](#d-cvopt)
    - [CVOPT Options](#cvopt-options)
- [B. AS](#b-as)
  - [A. as1 (as)](#a-as1-as)
    - [AS Options](#as-options)
  - [B. as2](#b-as2)
    - [AS2 Options](#as2-options)
- [C. LD](#c-ld)
  - [Options](#options)
- [D. AR](#d-ar)
  - [Keys](#keys)
- [E. STRIP](#e-strip)
- [F. Userspace emulator](#f-userspace-emulator)
  - [Using the emulator](#using-the-emulator)
  - [System Console](#system-console-front-panel)
    - [Building V4PANEL](#building-v4panel)
    - [Usage](#usage)
- [G. Disassembler](#g-disassembler)
  - [A. v4dis](#a-v4dis)
    - [Disassembler Options](#disassembler-options)
- [H. Crash dumps (dumpinfo)](#h-crash-dumps-dumpinfo)
  - [Dumpinfo Options](#dumpinfo-options)

## Building

> [!NOTE]
>
> build.c uses github.com/tsoding/nob.h
> it will rebuild itself if build.c changes
>
> if rebuilt, you might want to:
>
> linux: `rm build.old`
>
> windows: `rm build.exe.old build.exe.obj`

### Linux

```bash
cc build.c -o build 
./build
```

### Windows

```batch
gcc build.c -o build.exe    :: mingw gcc
clang build.c -o build.exe  :: mingw clang, or msvc/llvm clang
clang-cl build.c
cl build.c

build [all|clean|debug|strip]
```

## Installation

### Linux Installation

#### Dependencies

> [!NOTE]
>
> If optional system libraries are available (libarchive, libcurl, ncurses), they will be used. Without ncurses, the UI falls back to plaintext.
>
> If libraries are not available, the installer selectively shells out to `tar`, `gzip`, and `curl`/`wget` instead of depending on missing libraries.

##### Minimal

```bash
# fedora
sudo dnf install gcc util-linux kmod curl tar xz gzip
# arch
sudo pacman -S --needed base-devel util-linux kmod curl tar xz gzip
# ubuntu
sudo apt install build-essential util-linux kmod curl tar xz-utils gzip
```

##### Full

```bash
# fedora
sudo dnf install gcc util-linux kmod tar xz ncurses-devel libcurl-devel libarchive-devel zlib-devel
# arch
sudo pacman -S --needed base-devel util-linux kmod tar xz ncurses curl libarchive zlib
# ubuntu
sudo apt install build-essential util-linux kmod tar xz-utils libncurses-dev libcurl4-openssl-dev libarchive-dev zlib1g-dev
```

#### Using the Installer

```bash
# build + launch installer
sudo ./build install
# optionally use installer CLI
sudo tmp/v4linux-setup [--help]
```

https://github.com/user-attachments/assets/9949f3d5-ca4b-4b85-8076-87e012d4fada

#### Uninstall

```bash
sudo v4-uninstall [--purge-v4] [--purge-bin] [--purge-all]
```

- --purge-v4      Also delete /opt/v4/sys
- --purge-bin     Also delete /opt/v4/bin
- --purge-all     Delete both /opt/v4/sys and /opt/v4/bin

This also installs the native toolchain:

```bash
$ ls -l /usr/bin/v4*
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-ar -> /opt/v4/bin/ar
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-as -> /opt/v4/bin/as
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-as2 -> /opt/v4/bin/as2
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-cc -> /opt/v4/bin/cc11
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-cc0 -> /opt/v4/bin/cc0
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-cc1 -> /opt/v4/bin/cc1
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-disasm -> /opt/v4/bin/v4dis
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-ld -> /opt/v4/bin/ld
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-strip -> /opt/v4/bin/strip
lrwxrwxrwx 1 root root -- MMM DD --:-- /usr/bin/v4-uninstall -> /opt/v4/bin/uninstall
```

### Windows Installation

There is no installer yet.

## A. CC

The CC Compiler is built of many pieces, as the original had memory constraints:

- A. cc / cc11
- B. c0 / cc0
- C. c1 / cc1
- D. c2 / cc2

### A. cc11

```bash
cc [-c] [-S] [-O] [-P] [-p] [-2 | -20] [-t] [options/files...]
# if installed: 
# v4-cc [-c] [-S] [-O] [-P] [-p] [-2 | -20] [-t] [options/files...]
# man v4-cc
```

#### CC Options

- -c: Compile and assemble into objects (.o), no link.
- -S: Compile into assembly (.s), no assemble or link (implies -c).
- -O: Run the peephole optimizer pass (c2) on the assembly code.
- -P: Preprocess C source files only, saving expanded output into .i files (suppress comp, asm, and link).
- -p: Prepare for profiling; passes -P to pass 0 (cc0) and links with mcrt0.o.
- -2: Link with the alternate runtime startup file crt2.o.
- -20 (or any characters following -2): Link with crt20.o and pass -l2 to the linker.
- -t: Accepted/ignored option.
- Any options left unrecognized (e.g. `-l<lib>`) or files (e.g. .o files) are passed to the linker (ld).

### B. Pass 0

```bash
cc0 <infile> <ascii_out> <binary_out> [-P]
```

#### CC0 Options

- infile: Input C source file (or preprocessor output).
- ascii_out: Output for text assembly directives (data, string literals, function labels, etc.).
- binary_out: Output binary temp file holding serialized intermediate representation (IR) expression trees.
- -P (or any 4th argument, argc > 4): Optional, enables profiling mode (proflg), altering function prologues (jsr r5,mrsave).

### C. Pass 1

```bash
cc1 <ascii_in> <binary_in> <outfile>
```

#### CC1 Options

- ascii_in: Input tree boundary ASCII temp file produced by cc0.
- binary_in: Input IR tree binary temp file produced by cc0.
- outfile: Output where assembly is written.

### D. cvopt

```bash
cvopt [-n] [infile [outfile]]
```

#### CVOPT Options

- -n: Disables fp support (nofloat = 1).
- infile (optional): Input pattern/table description. If omitted, reads from stdin.
- outfile (optional): Output C source to generate. If omitted, writes to stdout.

## B. AS

The AS Assembler is also split like the original:

- A. as / as1
- B. as2

### A. as1 (as)

```bash
as [-] file ...
# if installed: 
# v4-as [-] file ...
# man v4-as
```

#### AS Options

- -: Treat undefined symbols as external/global references rather than errors (passes `-g` to `as2`).
- file ...: One or more assembly (.s) source files to assemble together into a single module.
- Environment:
  - TMPDIR: Directory to create intermediate pass files (`atm1a`–`atm4Z`). Defaults to `/tmp`.
  - AS2: Explicit path to the pass 2 executable (`as2`). If unset, checks the directory containing `as`, then searches `PATH`.
- Outputs: Executes `as2` upon pass 1 completion to generate `a.out` in the current working directory.

### B. as2

```bash
as2 <tmp1> <tmp2> <tmp3> <tmp4> [-g]
```

#### AS2 Options

- tmp1: Tokenized intermediate instruction and code produced by pass 1.
- tmp2: Local numeric label table produced by pass 1.
- tmp3: Serialized user symbol table dump produced by pass 1.
- tmp4: Secondary text overflow/spill temporary file produced by pass 1.
- -g (or any 5th arg, `(argc >= 6)`): Optional, marks undefined symbols as global (`defund = 040`) for later resolution by `ld`.

## C. LD

```bash
ld [-s] [-n] [-x] [-r] [-d] [-u sym] [-e sym] [-l[x]] file ...
# if installed: 
# v4-ld [-s] [-n] [-x] [-r] [-d] [-u sym] [-e sym] [-l[x]] file ...
# man v4-ld
```

### Options

- -s: Squash: write no symbol table at all (implies -x).
- -n: Make the text read-only/shareable: magic 0410, text rounded to 64 bytes, data starting on an 8K boundary.
- -x: Do not enter local symbols in the output symbol table.
- -r: Keep relocation bits so the output can be linked again (partial link). This also happens automatically if undefined symbols remain.
- -d: Define common regions (and `_end`, `_etext`, `_edata`) even when relocation bits are kept.
- -u sym: Enter `sym` as undefined so that an archive member defining it is loaded.
- -e sym: Use `sym` as the entry point.
- -l: Search the library `liba.a`; `-lx` searches `libx.a` (only the first letter after `-l` is used, so `-l2` is `lib2.a` for instance.)
- file ...: Object files (.o) and/or archives (.a). Archive members are only loaded if they define a symbol that is currently undefined, so order matters. Unknown `-` options are ignored, as in the original.

## D. AR

```bash
ar key afile [name ...]
# if installed: 
# v4-ar key afile [name ...]
# man v4-ar
```

### Keys

- r: Replace the named files in the archive, or add them at the end if they are not there. Creates the archive if it does not already exist.
- u: Update: replace a member only if the file of that name is newer than the member. With no names, every member for which a newer file exists in the current directory is replaced. Names that match no member are added.
- d: Delete the named members.
- x: Extract the named members (all of them if none are named) into the current directory.
- t: Print the table of contents (only the named members, if any).
- v: Verbose. Print one line per member that is acted on: `a` added, `r` replaced, `c` copied unchanged, `d` deleted, `x` extracted.

## E. STRIP

```bash
strip file ...
# if installed: 
# v4-strip file ...
# man v4-strip
```

## F. Userspace emulator

> [!NOTE]
>
> PDP-11 Executables can be identified via the file command on most non-containerized distributions, if unrecognized, install magic definitions for your specific GNU/Linux distribution.

The userspace emulator translates Unix V4 syscalls to API calls supported on the host system (win32, or POSIX apis and Linux syscalls), and handles host integrations (from fixing time overflows, to implementing forking on Windows).

The emulator contains a standalone PDP-11/45 Emulator, supporting the base instructions, EIS instructions, and FP-11 Floating Point Unit instructions used in Unix V4 programs on the PDP-11/40 and PDP-11/45.

> [!WARNING]
>
> Like any other executable file format, do not trust unknown PDP-11 a.out executables or run them on your system. They can exec/fork (even on windows) other non PDP-11 binaries on your system, use host file descriptors, and properly inherit root privileges if launched as root or via `sudo`, or when ran as "Administrator" on Windows.
>
> Unlike other PDP-11 emulators, there is no hardware level emulation, thus programs depending on slow clock speeds, devices, or hardware/IO/kernel instructions will break.

### Using the emulator

> [!NOTE]
>
>If you experience issues with original V4 binaries, file an issue, and a patch for emulator (or a symbol hook) will be looked into!

- Linux

  ```bash
  $ /var/run/v4/bin/sh
  % ls /
  bin
  dev
  etc
  home # Host /home
  host # Host /
  lib
  mnt
  tmp
  unix
  usr
  % echo hello world > file.txt
  % cat file.txt | /host/usr/bin/grep hello
  hello world
  ```

- Windows

  <details>
  <summary>V4 Image Mirrors</summary>
  <b>STOCK:</b>
  <pre><code>https://danielm.pages.dev/useful/unix_v4.tar.xz
  https://dmcguire.pages.dev/useful/unix_v4.tar.xz</code></pre>
  <b>*DEBUG:</b>
  <pre><code>https://danielm.pages.dev/useful/unix_v4_debug.tar.xz
  https://dmcguire.pages.dev/useful/unix_v4_debug.tar.xz</code></pre>

  You can use a tool like <a href="https://7-zip.org/download.html">7-Zip</a> to extract these archives to /sys/ (where `/` is the root of this repository).

  <sub><sub>*Binaries rebuilt from original code without being stripped. All binaries that do not have identical code and data segments to the original when rebuilt with are left unchanged from the stock image.</sub></sub>

  <sub>Contact me <a href="mailto:danielmcguire2023@gmail.com">here</a> to host additional mirrors.</sub>
  </details>

  ```batch
  > rem v4run converts path arguments (e.g. C:\myfile.txt, ..\path\file.txt) to proper 
  > rem root relative paths (e.g. /host/c/myfile.txt, /host/x/source/repos/path/file.txt)
  > rem bin\v4run.exe <program> <args>
  > bin\v4run.exe
  % ls /
  bin
  dev
  etc
  host
  lib
  mnt
  tmp
  unix
  usr
  % ^C
  > rem same as:
  > bin\v4win.exe -r sys --host --here /bin/sh
  %
  ```

### System Console (front panel)

The system console is emulated as well:

![UI Image](/assets/screens/ui.png)

#### Building V4PANEL

```bash
cmake -S tools/frontpanel -B scbuild [-DCMAKE_BUILD_TYPE=Release]
cmake --build scbuild
```

#### Usage

- Windows
  - Term 1

    ```powershell
    $env:V4PANEL="v4panel.bin"
    $env:V4WIN_SLOW=1 # Optional, emulates realistic timing
    .\bin\v4run <program>
    ```

  - Term 2

    ```batch
    .\scbuild\bin\pdp11-panel.exe v4panel.bin
    ```

- Linux
  - Term 1

    ```bash
    V4PANEL=/tmp/v4panel.bin ./bin/v4linux --slow --host -r /var/run/v4/ <program>
    ```

  - Term 2

    ```bash
    ./scbuild/pdp11-panel
    ```

- Network

  - Term 1

    Same as above

  - Term 2 (Server)
    - Windows

      ```powershell
      > .\scbuild\bin\pdp11-paneld.exe [PANEL_FILE] [--listen HOST:PORT]
      serving C:\Users\You\AppData\Local\Temp\v4panel.bin on 127.0.0.1:1145
      ```

    - Linux

      ```bash
      $ ./scbuild/pdp11-paneld [PANEL_FILE] [--listen HOST:PORT]
      serving /tmp/v4panel.bin on 127.0.0.1:1145
      ```

  - Term 3 (Client)
    - Windows

      ```powershell
      .\scbuild\bin\pdp11-panel.exe --connect 127.0.0.1:1145
      ```

    - Linux

      ```bash
      ./scbuild/pdp11-panel --connect 127.0.0.1:1145
      ```

## G. Disassembler

### A. v4dis

```bash
v4dis [-a] [-k] [-n] [-s] [-v] [-L labels] <a.out>
# if installed: 
# v4-disasm [-a] [-k] [-n] [-s] [-v] [-L labels] <a.out>
# man v4-disasm
```

#### Disassembler Options

- `-a`: Enable address and octal instruction word comments aligned to column 40 in disassembly.
- `-k`: Allows privileged/kernel instructions (e.g., `halt`, `spl`, `reset`, `rti`, `rtt`) that are invalid in user-mode binaries.
- `-n`: Disable automatic text-to-data padding. By default, pure text binaries (`0410` NMAGIC) emit `.=.+...` padding to preserve the 8KB boundary for the `.data` segment.
- `-s`: Scans function prologues (for both standard C register-saving routines like `csv` and also manual frame setups) to make inferred C function prototype comments (e.g., `/ int name(int a0, int a1);`).
- `-v`: Emits stats out to `stderr`, which includes label allocation budgets, code/data byte distributions, and speculative walk validation counts.
- `-L <labels>`: Maximum label budget (defaults to 700). Sets the limit on synthesized local labels (`L...`, `F...`, `D...`, `B...`) to avoid crashing the V4 assembler.
- `<a.out>`: Input PDP-11 Unix V4 binary (`0407` executable or `0410` pure executable, use 'file <a.out>' for info).

## H. Crash dumps (dumpinfo)

When a guest program dies from a fatal signal, the emulator writes `v4linux-<pid>.v4dump` in the current directory. It is a V4DUMP file: a 256 byte header (magic `89 'V4DUMP' 0A`, version, CRC-32, the signal, fault address, address of the faulting instruction, r0-r7/PS, and the layout: text, data, bss, break, stack limit, initial sp) followed by sections for the memory map and bytes, FP accumulators, signal dispositions, open files, symbols, arguments, paths and the backtrace at crash time. Only live memory is stored (typically a few KB). The format is defined in `tools/common/v4dump.h`.

```bash
dumpinfo [-a] [-r] [-f] [-l] [-p] [-b] [-y] [-s N] [-m ADDR[,LEN]] [-c] [-x aout|raw -o FILE] <dumpfile>
# if installed:
# v4-dumpinfo [-a] [-r] [-f] [-l] [-p] [-b] [-y] [-s N] [-m ADDR[,LEN]] [-c] [-x aout|raw -o FILE] <dumpfile>
# man v4-dumpinfo
# man 5 v4dump
```

### Dumpinfo Options

- (none): Summary: process, crash location, registers, memory layout.
- `-a`: Everything except symbols and memory.
- `-r`: Registers and condition codes.
- `-f`: FP-11 accumulators and status.
- `-l`: Memory layout, region map (text/data/bss/heap/unmapped/stack/args) and file sections.
- `-p`: Paths, arguments, signal dispositions, open files.
- `-b`: Backtrace recorded when the program died.
- `-y`: Symbol table.
- `-s N`: N words of stack from sp, with symbolized return addresses.
- `-m ADDR[,LEN]`: Hex dump of memory (C number syntax, a leading `0` means octal).
- `-c`: Only verify integrity; exit status 0 if intact.
- `-x FORMAT -o FILE`: Extract the image. `aout` writes a 0407/0410 executable with the original symbols, for `v4-disasm` (text and data are as they were at the time of the crash); `raw` writes the flat 64K memory image.

```bash
v4-dumpinfo v4linux-1234.v4dump
v4-dumpinfo -x aout -o crashed.out v4linux-1234.v4dump && v4-disasm -a crashed.out
```

---

This product includes software developed or owned by Caldera International, Inc.
