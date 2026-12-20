#!/bin/sh
here=$(cd "$(dirname "$0")" && pwd)
emu=$here/../../tools/emulator
[ -n "$SIMH" ] && [ -x "$SIMH" ] || { echo "set SIMH=/path/to/simh/pdp11" >&2; exit 2; }
t=$(mktemp -d) || exit 2
trap 'rm -rf "$t"' EXIT INT TERM
${CC:-cc} -O1 -Wall -Wno-unused -DHAVE_TBIT -I"$emu" -I"$emu/linux" \
	"$here/harness.c" "$emu/cpu.c" "$emu/fpu.c" "$emu/state.c" -o "$t/harness" || exit 2
exec python3 "$here/difftest.py" --simh "$SIMH" --harness "$t/harness" "$@"
