#!/usr/bin/env python3
import argparse
import os
import random
import subprocess
import sys
import tempfile
from collections import Counter, defaultdict

ARENA = 0o6000
AW = 64
IPC = 0o1000
KSP = 0o72000
IO_PAGE = 0o160000
HANDLER = {0o4: 0o70000, 0o10: 0o70100, 0o14: 0o70200, 0o20: 0o70300,
           0o30: 0o70400, 0o34: 0o70500, 0o244: 0o70600}
HANDLER_VEC = {v: k for k, v in HANDLER.items()}
FILL = 0o4

EDGE16 = [0, 1, 2, 0o377, 0o200, 0o177, 0o177400, 0o100000, 0o77777,
          0o100001, 0o177777, 0o177776, 0o40000, 0o140000, 0o125252,
          0o52525, 0o100377, 0o77400, 0o377, 0o100200]

def m16(x):
    return x & 0xFFFF

class Case:
    def __init__(self, cid):
        self.id = cid
        self.family = "?"
        self.text = ""
        self.words = []
        self.regs = [None] * 8
        self.ps = 0
        self.arena = [0] * AW

    @property
    def nbytes(self):
        return 2 * len(self.words)

    def harness_line(self):
        f = [oct(self.id)[2:], oct(IPC)[2:], oct(len(self.words))[2:]]
        f += [oct(w & 0xFFFF)[2:] for w in self.words]
        f += [oct(self.regs[i] & 0xFFFF)[2:] for i in range(6)]
        f += [oct(self.regs[6] & 0xFFFF)[2:], oct(self.ps)[2:]]
        f += [oct(a & 0xFFFF)[2:] for a in self.arena]
        return "C " + " ".join(f)

MODE_FMT = {0: "R%d", 1: "(R%d)", 2: "(R%d)+", 3: "@(R%d)+", 4: "-(R%d)",
            5: "@-(R%d)", 6: "X(R%d)", 7: "@X(R%d)"}

def opname(mode, reg, extra=None):
    if reg == 7:
        if mode == 2:
            return "#%o" % extra
        if mode == 3:
            return "@#%o" % extra
        if mode == 6:
            return "X(PC)"
        if mode == 7:
            return "@X(PC)"
    return MODE_FMT[mode] % reg

class Gen:
    def __init__(self, seed):
        self.r = random.Random(seed)

    def val(self):
        x = self.r.random()
        if x < 0.45:
            return self.r.choice(EDGE16)
        if x < 0.55:
            return self.r.randrange(0, 20)
        return self.r.randrange(0, 65536)

    def arena_addr(self, byte=False, allow_odd=True):
        a = ARENA + 2 * self.r.randrange(10, 54)
        if (byte or allow_odd) and self.r.random() < (0.5 if byte else 0.04):
            a += 1
        return a

    def fill_addr(self):
        a = 0o2000 + 2 * self.r.randrange(0, 200)
        if self.r.random() < 0.05:
            a |= 1
        return a

    def arena_word(self):
        x = self.r.random()
        if x < 0.35:
            return self.val()
        if x < 0.8:
            a = ARENA + 2 * self.r.randrange(4, 60)
            if self.r.random() < 0.08:
                a += 1
            return a
        return self.r.randrange(0, 65536)

    def operand(self, c, mode, reg, size, jump=False):
        r = self.r
        wild = r.random() < 0.10

        def tgt():
            if jump:
                return self.fill_addr()
            return self.arena_addr(byte=(size == 1))

        def setreg(v):
            if c.regs[reg] is None:
                c.regs[reg] = v

        def cell():
            return ARENA + 2 * r.randrange(10, 54)

        def setcell(a, v):
            c.arena[(a - ARENA) // 2] = v

        extra = None
        inc = 2 if (reg >= 6 and size < 2) or size == 2 else size
        if mode == 0:
            if reg < 7:
                setreg(self.val() if reg < 6 else self.arena_addr(False, False))
        elif mode in (1, 2) and reg < 7:
            setreg(self.r.randrange(65536) if wild else tgt())
        elif mode == 3 and reg < 7:
            cl = cell()
            setreg(cl)
            if c.regs[reg] == cl or True:
                p = self.r.randrange(65536) if wild else tgt()
                if 0 <= c.regs[reg] - ARENA < 2 * AW:
                    setcell(c.regs[reg] & ~1, p)
        elif mode == 4 and reg < 7:
            setreg((self.r.randrange(65536) if wild else tgt()) + inc)
        elif mode == 5 and reg < 7:
            cl = cell()
            setreg(cl + 2)
            if 0 <= c.regs[reg] - 2 - ARENA < 2 * AW:
                setcell((c.regs[reg] - 2) & ~1,
                        self.r.randrange(65536) if wild else tgt())
        elif mode == 6 and reg < 7:
            setreg(self.arena_addr(False, False))
            extra = m16((self.r.randrange(65536) if wild else tgt()) - c.regs[reg])
            c.words.append(extra)
        elif mode == 7 and reg < 7:
            setreg(self.arena_addr(False, False))
            cl = cell()
            extra = m16(cl - c.regs[reg])
            c.words.append(extra)
            setcell(cl, self.r.randrange(65536) if wild else tgt())
        elif reg == 7:
            if mode == 2:           # immediate
                extra = self.val()
                c.words.append(extra)
            elif mode == 3:         # absolute
                extra = tgt() if not wild else self.r.randrange(65536)
                c.words.append(extra)
            elif mode == 6:         # relative
                c.words.append(0)
                pcafter = IPC + 2 * len(c.words)
                t = tgt() if not wild else self.r.randrange(65536)
                c.words[-1] = m16(t - pcafter)
            elif mode == 7:         # relative deferred
                c.words.append(0)
                pcafter = IPC + 2 * len(c.words)
                cl = cell()
                c.words[-1] = m16(cl - pcafter)
                setcell(cl, self.r.randrange(65536) if wild else tgt())
        return opname(mode, reg, extra)

    def mode_reg(self):
        r = self.r
        mode = r.randrange(8)
        reg = r.choice([0, 1, 2, 3, 4, 5, 0, 1, 2, 3, 6, 7])
        return mode, reg

    def finish(self, c):
        r = self.r
        for i in range(6):
            if c.regs[i] is None:
                c.regs[i] = self.val() if r.random() < 0.7 else self.arena_addr()
        if c.regs[6] is None:
            c.regs[6] = ARENA + 2 * r.randrange(10, 50)
        c.ps = r.randrange(16)
        if r.random() < 0.08:
            c.ps |= 0o20
        return c

    def new(self, cid):
        c = Case(cid)
        c.arena = [self.arena_word() for _ in range(AW)]
        c.words = [0]
        return c

    DOP = {0o01: "MOV", 0o02: "CMP", 0o03: "BIT", 0o04: "BIC", 0o05: "BIS",
           0o06: "ADD", 0o11: "MOVB", 0o12: "CMPB", 0o13: "BITB",
           0o14: "BICB", 0o15: "BISB", 0o16: "SUB"}
    SOP = {0o50: "CLR", 0o51: "COM", 0o52: "INC", 0o53: "DEC", 0o54: "NEG",
           0o55: "ADC", 0o56: "SBC", 0o57: "TST", 0o60: "ROR", 0o61: "ROL",
           0o62: "ASR", 0o63: "ASL"}

    def gen_dop(self, c):
        op = self.r.choice(list(self.DOP))
        byte = op in (0o11, 0o12, 0o13, 0o14, 0o15)
        sz = 1 if byte else 2
        sm, sr = self.mode_reg()
        dm, dr = self.mode_reg()
        c.family = "dop"
        t1 = self.operand(c, sm, sr, sz)
        t2 = self.operand(c, dm, dr, sz)
        c.words[0] = (op << 12) | (sm << 9) | (sr << 6) | (dm << 3) | dr
        c.text = "%s %s,%s" % (self.DOP[op], t1, t2)

    def gen_sop(self, c):
        r = self.r
        sop = r.choice(list(self.SOP))
        byte = r.random() < 0.4
        dm, dr = self.mode_reg()
        t = self.operand(c, dm, dr, 1 if byte else 2)
        c.words[0] = (0o100000 if byte else 0) | (sop << 6) | (dm << 3) | dr
        c.family = "sop"
        c.text = "%s%s %s" % (self.SOP[sop], "B" if byte else "", t)

    def gen_misc1(self, c):
        r = self.r
        name, ir, sz = r.choice([
            ("SWAB", 0o000300, 2), ("SXT", 0o006700, 2),
            ("MFPI", 0o006500, 2), ("MTPI", 0o006600, 2),
            ("MFPD", 0o106500, 2), ("MTPD", 0o106600, 2),
            ("MTPS", 0o106400, 1), ("MFPS", 0o106700, 1)])
        dm, dr = self.mode_reg()
        t = self.operand(c, dm, dr, sz)
        c.words[0] = ir | (dm << 3) | dr
        c.family = "misc1"
        c.text = "%s %s" % (name, t)

    def gen_jump(self, c):
        r = self.r
        dm, dr = self.mode_reg()
        if r.random() < 0.5:
            t = self.operand(c, dm, dr, 2, jump=True)
            c.words[0] = 0o000100 | (dm << 3) | dr
            c.text = "JMP %s" % t
        else:
            link = r.randrange(8)
            t = self.operand(c, dm, dr, 2, jump=True)
            c.words[0] = 0o004000 | (link << 6) | (dm << 3) | dr
            c.text = "JSR R%d,%s" % (link, t)
        c.family = "jump"

    def gen_rts(self, c):
        r = self.r
        reg = r.randrange(8)
        k = r.randrange(10, 50)
        sp_is_reg = reg == 6
        if reg not in (6, 7):
            c.regs[reg] = self.fill_addr()
        c.regs[6] = ARENA + 2 * k
        c.arena[k] = self.fill_addr()
        c.words[0] = 0o000200 | reg
        c.family = "rts"
        c.text = "RTS R%d" % reg

    def gen_rti(self, c):
        r = self.r
        k = r.randrange(10, 50)
        c.regs[6] = ARENA + 2 * k
        c.arena[k] = self.fill_addr()
        c.arena[k + 1] = r.randrange(65536) if r.random() < 0.7 else r.randrange(32)
        name, ir = r.choice([("RTI", 0o000002), ("RTT", 0o000006)])
        c.words[0] = ir
        c.family = "rti"
        c.text = name

    def gen_mark(self, c):
        nn = self.r.randrange(64)
        c.regs[5] = self.fill_addr()
        c.regs[6] = ARENA + 2 * self.r.randrange(10, 50)
        c.words[0] = 0o006400 | nn
        c.family = "mark"
        c.text = "MARK %o" % nn

    def gen_eis(self, c):
        r = self.r
        op = r.choice([0o070, 0o071, 0o072, 0o073, 0o074])
        name = {0o070: "MUL", 0o071: "DIV", 0o072: "ASH", 0o073: "ASHC",
                0o074: "XOR"}[op]
        reg = r.randrange(8)
        dm, dr = self.mode_reg()
        if reg < 6:
            if c.regs[reg] is None:
                c.regs[reg] = self.val()
        t = self.operand(c, dm, dr, 2)

        if op in (0o072, 0o073) and dm == 0 and dr < 6 and r.random() < 0.8:
            c.regs[dr] = r.choice([0, 1, 2, 15, 16, 17, 31, 32, 33, 62, 63,
                                   0o77, 0o40, 0o37, 0o100001, 0o177777])
        if op == 0o071 and dm == 0 and dr < 6 and r.random() < 0.5:
            c.regs[dr] = r.choice([0, 1, 0o177777, 2, 0o100000, 0o77777, 3])
        c.words[0] = (op << 9) | (reg << 6) | (dm << 3) | dr
        c.family = "eis"
        c.text = "%s R%d,%s" % (name, reg, t)

    def gen_sob(self, c):
        reg = self.r.randrange(8)
        off = self.r.randrange(64)
        if reg < 6:
            c.regs[reg] = self.r.choice([0, 1, 2, 3, 0o177777, 0o100000])
        c.words[0] = 0o077000 | (reg << 6) | off
        c.family = "sob"
        c.text = "SOB R%d,%o" % (reg, off)

    BR = ["BR", "BNE", "BEQ", "BGE", "BLT", "BGT", "BLE", None, "BPL", "BMI",
          "BHI", "BLOS", "BVC", "BVS", "BCC", "BCS"]

    def gen_branch(self, c):
        k = self.r.randrange(16)
        if self.BR[k] is None:
            k = 0
        off = self.r.randrange(256)
        if off == 0o377:
            off = 0o20
        ir = ((0o000400 + 0o400 * k) if k < 8 else (0o100000 + 0o400 * (k - 8))) | off
        c.words[0] = ir
        c.family = "branch"
        c.text = "%s %o" % (self.BR[k], off)

    def gen_ctl(self, c):
        r = self.r
        choice = r.choice([
            ("HALT", 0), ("RESET", 5), ("BPT", 3), ("IOT", 4),
            ("EMT", 0o104000 | r.randrange(256)),
            ("TRAP", 0o104400 | r.randrange(256)),
            ("SPL", 0o000230 | r.randrange(8)),
            ("CC", 0o000240 | r.randrange(32)),
            ("NOP", 0o000240)])
        c.words[0] = choice[1]
        c.family = "ctl"
        c.text = "%s %06o" % (choice[0], choice[1])

    def gen_rawir(self, c):
        r = self.r
        while True:
            ir = r.randrange(65536)
            if ir == 1 or (ir >> 12) == 0o17:
                continue
            break
        c.words[0] = ir
        c.family = "rawir"
        c.text = "IR=%06o" % ir
        mode, reg = (ir >> 3) & 7, ir & 7

        for _ in range(2):
            m, g = r.randrange(8), r.randrange(8)
            if (ir >> 12) in (0, 0o10) or True:
                if r.random() < 0.5:
                    c.words.append(self.arena_addr() if r.random() < 0.5 else self.val())
        for i in range(6):
            c.regs[i] = self.arena_addr() if r.random() < 0.7 else self.val()

    FAMS = [("dop", 30), ("sop", 14), ("misc1", 6), ("jump", 5), ("rts", 1),
            ("rti", 2), ("mark", 1), ("eis", 14), ("sob", 2), ("branch", 6),
            ("ctl", 3), ("rawir", 8)]

    def make(self, cid, fam=None, ir=None):
        c = self.new(cid)
        if ir is not None:
            c.words[0] = ir
            c.family = "rawir"
            c.text = "IR=%06o" % ir
            for i in range(6):
                c.regs[i] = self.arena_addr() if self.r.random() < 0.7 else self.val()
            c.words.append(self.arena_addr())
            return self.finish(c)
        if fam is None:
            names = [f for f, w in self.FAMS]
            ws = [w for f, w in self.FAMS]
            fam = self.r.choices(names, ws)[0]
        getattr(self, "gen_" + fam)(c)
        return self.finish(c)

def simh_prelude():
    s = ["set cpu 11/45", "set cpu 256K", "set cpu nodebug" if False else "",
         "deposit 0-157776 %o" % FILL]
    for v, h in HANDLER.items():
        s.append("deposit %o %o" % (v, h))
        s.append("deposit %o 340" % (v + 2))
        s.append("deposit %o 0" % h)
    return [x for x in s if x]

def base_word(addr):
    for v, h in HANDLER.items():
        if addr == v:
            return h
        if addr == v + 2:
            return 0o340
        if addr == h:
            return 0
    return FILL


def simh_case_script(c, prev_wild):
    s = ["echo @@ %o" % c.id, "reset cpu"]
    for a in prev_wild:
        s.append("deposit %o %o" % (a, base_word(a)))
    s.append("deposit 0-376 %o" % FILL)
    s.append("deposit 2000-3776 %o" % FILL)
    for v, h in HANDLER.items():
        s.append("deposit %o %o" % (v, h))
        s.append("deposit %o 340" % (v + 2))
        s.append("deposit %o 0" % h)
    for i in range(0, 8):
        s.append("deposit %o %o" % (IPC + 2 * i, FILL))
    for i, w in enumerate(c.words):
        s.append("deposit %o %o" % (IPC + 2 * i, w))
    s.append("deposit %o %o" % (IPC + c.nbytes, 0o104000))
    for i, a in enumerate(c.arena):
        s.append("deposit %o %o" % (ARENA + 2 * i, a))
    for i in range(6):
        s.append("deposit R%d %o" % (i, c.regs[i]))
    s.append("deposit USP %o" % c.regs[6])
    s.append("deposit KSP %o" % KSP)
    s.append("deposit PSW %o" % (0o170000 | c.ps))
    s.append("deposit PC %o" % IPC)
    s.append("step 6")
    s.append("examine PC")
    s.append("examine R0-R5")
    s.append("examine USP")
    s.append("examine KSP")
    s.append("examine %o-%o" % (KSP - 4, KSP - 2))
    s.append("examine %o-%o" % (ARENA, ARENA + 2 * AW - 2))
    return s


def parse_simh(text):
    out = {}
    cur = None
    for line in text.splitlines():
        line = line.rstrip()
        if line.startswith("@@ "):
            cur = {"mem": {}}
            out[int(line[3:], 8)] = cur
            continue
        if cur is None or ":\t" not in line:
            continue
        k, v = line.split(":\t", 1)
        v = v.split()[0] if v.split() else ""
        try:
            val = int(v, 8)
        except ValueError:
            continue
        if k[0].isalpha():
            cur[k] = val
        else:
            cur["mem"][int(k, 8)] = val
    return out


def run_simh(simh, cases, wild_by_id, timeout=600):
    script = simh_prelude()
    prev = []
    for c in cases:
        script += simh_case_script(c, prev)
        prev = wild_by_id.get(c.id, [])
    script.append("exit")
    with tempfile.NamedTemporaryFile("w", suffix=".ini", delete=False) as f:
        f.write("\n".join(script) + "\n")
        path = f.name
    try:
        p = subprocess.run([simh, path], capture_output=True, text=True,
                           timeout=timeout)
    finally:
        os.unlink(path)
    return parse_simh(p.stdout)


def run_harness(harness, cases):
    inp = "\n".join(c.harness_line() for c in cases) + "\n"
    p = subprocess.run([harness], input=inp, capture_output=True, text=True,
                       timeout=600)
    res = {}
    for line in p.stdout.splitlines():
        t = line.split()
        if not t or t[0] != "R":
            continue
        cid = int(t[1], 8)
        kind = t[2]
        pc = int(t[3], 8)
        regs = [int(x, 8) for x in t[4:11]]
        ps = int(t[11], 8)
        fa = None if t[12] == "-" else int(t[12], 8)
        arena = [int(x, 8) for x in t[13:13 + AW]]
        rest = t[13 + AW:]
        assert rest[0] == "W"
        n = int(rest[1])
        wild = {}
        for w in rest[2:2 + n]:
            a, v = w.split(":")
            wild[int(a, 8)] = int(v, 8)
        res[cid] = dict(kind=kind, pc=pc, regs=regs, ps=ps, fault=fa,
                        arena=arena, wild=wild)
    return res

def normalise_simh(c, s):
    if "PC" not in s:
        return None
    hp = s["PC"] - 2
    vec = HANDLER_VEC.get(hp)
    if vec is None or s.get("KSP") != KSP - 4:
        return dict(kind="?", why="did not reach a trap handler (PC=%o KSP=%o)"
                    % (s["PC"], s.get("KSP", 0)))
    pushed_pc = s["mem"].get(KSP - 4)
    pushed_ps = s["mem"].get(KSP - 2)
    sentinel = IPC + c.nbytes
    code_end = sentinel + 6
    kind, pc = None, pushed_pc
    if vec == 0o30 and pushed_pc == sentinel + 2:
        kind, pc = "N", sentinel
    elif vec == 0o20 and not (IPC <= pushed_pc - 2 <= code_end):
        kind, pc = "N", pushed_pc - 2
    elif vec == 0o4 and not (IPC <= pushed_pc <= code_end):
        kind, pc = "N", pushed_pc
    else:
        kind = "%o" % vec
    regs = [s["R%d" % i] for i in range(6)] + [s["USP"]]
    arena = [s["mem"][ARENA + 2 * i] for i in range(AW)]
    return dict(kind=kind, pc=pc, regs=regs, ps=pushed_ps & 0o37, arena=arena)


def unresolvable(c, e):
    if e["kind"] == "N":
        pc = e["pc"]
        sentinel = IPC + c.nbytes
        if ARENA <= pc < ARENA + 2 * AW + 2:
            return "jumped into arena"
        if IPC <= pc < sentinel or sentinel < pc <= sentinel + 8:
            return "jumped into test code"
        if pc < 0o400 or pc >= 0o70000:
            return "jumped to vector/handler area"
    if e["kind"] == "N" and e["pc"] in e["wild"]:
        return "overwrote its own jump target"
    if e["fault"] is not None and e["fault"] >= IO_PAGE:
        return "touched I/O page"
    if any(a >= IO_PAGE for a in e["wild"]):
        return "touched I/O page"
    sentinel = IPC + c.nbytes
    for a in e["wild"]:
        if a < 0o400 or IPC - 2 <= a <= sentinel + 8 or 0o70000 <= a < 0o73000:
            return "wrote vectors/own code/handlers"
    return None


def compare(c, e, s):
    diffs = []
    if e["kind"] != s["kind"]:
        diffs.append("outcome: emu=%s simh=%s" % (
            "normal" if e["kind"] == "N" else "trap@%s" % e["kind"],
            "normal" if s["kind"] == "N" else "trap@%s" % s["kind"]))
        return diffs
    if e["pc"] != s["pc"]:
        diffs.append("PC: emu=%06o simh=%06o" % (e["pc"], s["pc"]))
    names = ["R0", "R1", "R2", "R3", "R4", "R5", "SP"]
    for i in range(7):
        if e["regs"][i] != s["regs"][i]:
            diffs.append("%s: emu=%06o simh=%06o" % (names[i], e["regs"][i], s["regs"][i]))
    if e["ps"] != s["ps"]:
        diffs.append("PSW(T,NZVC): emu=%02o simh=%02o" % (e["ps"], s["ps"]))
    for i in range(AW):
        if e["arena"][i] != s["arena"][i]:
            diffs.append("mem[%06o]: emu=%06o simh=%06o" % (
                ARENA + 2 * i, e["arena"][i], s["arena"][i]))
    return diffs


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--simh", required=True, help="path to SIMH pdp11 binary")
    ap.add_argument("--harness", default=os.path.join(os.path.dirname(__file__), "harness"))
    ap.add_argument("--count", type=int, default=5000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--family", help="restrict to one family")
    ap.add_argument("--ir", help="test one instruction word (octal) with random operands")
    ap.add_argument("--show", type=int, default=12, help="mismatches to print per family")
    ap.add_argument("--faults", action="store_true",
                    help="also report differences in CC/registers at the moment of a fault")
    a = ap.parse_args()

    g = Gen(a.seed)
    ir = int(a.ir, 8) if a.ir else None
    cases = [g.make(i + 1, a.family, ir) for i in range(a.count)]

    emu = run_harness(a.harness, cases)
    wild = {cid: sorted(r["wild"]) for cid, r in emu.items()}
    sim = run_simh(a.simh, cases, wild)

    stats = Counter()
    bad = defaultdict(list)
    skipped = Counter()
    for c in cases:
        e = emu.get(c.id)
        if e is None:
            stats["harness-missing"] += 1
            continue
        why = unresolvable(c, e)
        if why:
            skipped[why] += 1
            continue
        sraw = sim.get(c.id)
        s = normalise_simh(c, sraw) if sraw else None
        if s is None or s["kind"] == "?":
            skipped["simh: " + (s["why"] if s else "no output")[:40]] += 1
            continue
        d = compare(c, e, s)

        if not d and e["wild"]:
            for addr, v in e["wild"].items():
                sv = sraw["mem"].get(addr)
                if sv is not None and sv != v:
                    d.append("stray write [%06o]: emu=%06o simh=%06o" % (addr, v, sv))
        if d and not a.faults and e["kind"] != "N" and e["kind"] == s["kind"]:
            only_state = all(x.split(":")[0] in
                             ("R0", "R1", "R2", "R3", "R4", "R5", "SP", "PSW(T,NZVC)")
                             or x.startswith("mem[") for x in d)
            if only_state:
                stats["fault-state-only"] += 1
                continue
        stats["ok" if not d else "MISMATCH"] += 1
        if d:
            bad[c.family].append((c, e, s, d))

    confirmed = defaultdict(list)
    nconf = 0
    for fam, lst in bad.items():
        for c, e, s, d in lst:
            sraw = run_simh(a.simh, [c], {}).get(c.id)
            s2 = normalise_simh(c, sraw) if sraw else None
            if s2 is None or s2["kind"] == "?":
                continue
            d2 = compare(c, e, s2)
            if d2:
                confirmed[fam].append((c, e, s2, d2))
                nconf += 1
    stats["MISMATCH"] = nconf
    stats["contamination"] = sum(len(v) for v in bad.values()) - nconf
    bad = confirmed
    print("cases: %d   ok: %d   mismatches: %d   fault-state-only diffs (hidden): %d"
          % (len(cases), stats["ok"], stats["MISMATCH"], stats["fault-state-only"]))
    print("(bulk-run false alarms cleared by isolated re-run: %d)" % stats["contamination"])
    if skipped:
        print("skipped (not comparable): %d  [%s]" % (
            sum(skipped.values()),
            ", ".join("%s: %d" % kv for kv in skipped.most_common(4))))

    by_mn = defaultdict(list)
    for fam, lst in bad.items():
        for item in lst:
            by_mn[item[0].text.split()[0].split("=")[0]].append(item)
    for mn, lst in sorted(by_mn.items(), key=lambda kv: -len(kv[1])):
        print("\n=== %s: %d mismatches ===" % (mn, len(lst)))
        for c, e, s, d in lst[:a.show]:
            print("  #%o  %s   words=%s  ps=%02o" % (
                c.id, c.text, " ".join("%06o" % w for w in c.words), c.ps))
            print("      init R0-R5,SP: " + " ".join("%06o" % r for r in c.regs[:7]))
            for x in d[:6]:
                print("      " + x)
    return 1 if stats["MISMATCH"] else 0


if __name__ == "__main__":
    sys.exit(main())
