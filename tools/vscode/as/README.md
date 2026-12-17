# Unix V4 PDP-11 Assembly

Syntax highlighting for `.s` files written for the Unix V4 assembler, including `v4-disasm` output.

Handles `/` comments, `\/ \< \> \%` operators, `'x` and `"xy` character constants, `<...>` strings,
local labels (`1:`, `1f`, `1b`), octal and `10.` decimal numbers, the built-in mnemonics, registers,
directives and `sys` names. Characters that `as` rejects are marked invalid.
