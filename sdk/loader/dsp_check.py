#!/usr/bin/env python3
"""Checks the change to the DSP Program against the C674x's own rules, which GNU as doesn't: it lets two loads share one data path.
That was the fault in 3.12, which gave no microphone sound on a radio. What the chip does then has not been measured.

    dsp_check.py PROGRAM.bin       any DSP Program (AIS image). Exit code 1 if something is wrong.

 every execute packet of the code: a functional unit once; one load/store per data path (T1, T2); a nonaligned load/store alone; one register
   per cross path, and two units at most on it; no two results in one register at the same time; at most four reads of a register. Loops in the loop buffer overlap with
   themselves: that is for the emulator, not seen here. A part of the program that doesn't start on a fetch packet is a table, and objdump leaves
   it out. So no branch to a fixed address may go to anything that wasn't read.
 the change, cycle by cycle from before the hook until after the return: nothing is read while a new value for it is on its way (so an interrupt
   can't change the result either), no unit delivers two results at the same time, only the registers it may use are written, one branch back, to the right place, with everything done by then.

Needs GNU binutils for tic6x-none-elf: in $TIC6X_BINUTILS (the folder with the programs), or on the PATH (tic6x-none-elf-as)."""

from __future__ import annotations

import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path[:0] = [str(REPO / "tools" / "dsp")]
from ais2elf import parse as ais_parse, write_elf  # noqa: E402

MEM = re.compile(r"^(ld|st)(b|bu|h|hu|w|nw|dw|ndw)$")
STORE = re.compile(r"^st")
NONALIGNED = {"ldnw", "ldndw", "stnw", "stndw"}
NO_RESULT = {"b", "bnop", "nop", "spmask", "spmaskr", "sploop", "sploopd", "sploopw", "spkernel", "rint", "dint"}
BRANCH = {"b", "bnop", "callp", "bdec", "bpos"}
# delay slots: when the result can be read. The low and high half of a pair can differ; the pair counts as the later one here.
DELAY = {**{o: 3 for o in "addsp subsp mpysp mpy32 mpyli dpsp dptrunc intsp intspu sptrunc spint mvd".split()}, "intdp": 4, "adddp": 6, "subdp": 6,
         "mpydp": 9, "mpyspdp": 6, "absdp": 1, "spdp": 1, "rcpdp": 1, "cmpgtdp": 1, "cmpltdp": 1, "mpy": 1, "mpyus": 1, "mpysu": 1, "rotl": 1}


def tool(name: str) -> str:
    d = os.environ.get("TIC6X_BINUTILS")
    for p in ([f"{d}/tic6x-none-elf-{name}", f"{d}/{name}"] if d else []) + [shutil.which(f"tic6x-none-elf-{name}") or ""]:
        if p and Path(p).exists():
            return p
    raise SystemExit(f"dsp_check.py needs {name} from GNU binutils for tic6x-none-elf: set TIC6X_BINUTILS to its folder")


class Insn:
    def __init__(self, addr: int, word: str, text: str):
        self.addr, self.text = addr, text
        t = text
        self.par = t.startswith("||")
        t = t[2:].strip() if self.par else t
        q = re.search(r"\s*\|\| nop (\d+)$", t)          # a protected load of a compact fetch packet: this many cycles
        self.held = int(q[1]) if q and q.start() else 1
        t = t[:q.start()] if q and q.start() else t
        q = re.match(r"\[(!?)([ab]\d+)\]\s*", t)
        self.cond = (q[1], q[2]) if q else None
        t = t[q.end():] if q else t
        self.op, _, rest = t.partition(" ")
        q = re.match(r"\.([LSMD])([12])(X?)(?:T([12]))?\s*", rest)
        self.unit, self.side, self.cross, self.path = (q[1] + q[2], q[2], bool(q[3]), q[4]) if q else (None, None, False, None)
        self.args = [a.strip() for a in (rest[q.end():] if q else rest).split(",") if a.strip()]
        self.compact = len(word.strip()) == 4
        a = self.args
        reads: list[str] = []
        self.writes: dict[str, int] = {}                  # register: delay slots
        regs = lambda s: re.findall(r"\b[ab]\d+\b", s)    # noqa: E731
        if MEM.match(self.op):
            st = bool(STORE.match(self.op))
            data, mem = (a[0], a[1]) if st else (a[1], a[0])
            reads += regs(mem)
            if re.search(r"\+\+|--", mem):
                self.writes[regs(mem)[0]] = 0
            if st:
                reads += regs(data)
            else:
                self.writes.update({r: 4 for r in regs(data)})
        elif self.op in NO_RESULT:
            reads += [r for s in a for r in regs(s)]
        elif a:
            reads += [r for s in a[:-1] for r in regs(s)]
            self.writes.update({r: DELAY.get(self.op, 0) for r in regs(a[-1])})
            if self.op in ("addk", "mvkh", "bdec"):
                reads += regs(a[-1])
        self.reads = reads
        n = 1
        if self.op == "nop":
            n = int(a[0]) if a else 1
        elif self.op in ("bnop", "addkpc") and len(a) > 1 and a[-1].isdigit():
            n = 1 + int(a[-1])
            if self.op == "addkpc":
                self.writes = {r: 0 for r in regs(a[1])}
                self.reads = []
        elif self.op == "callp":
            n = 6
        if MEM.match(self.op) and self.held > n and not STORE.match(self.op):
            n = self.held
        self.cycles = n


def program(image: bytes) -> list[Insn]:
    with tempfile.TemporaryDirectory() as t:
        secs, entry, _, _ = ais_parse(image)
        write_elf(f"{t}/p.elf", secs, entry)
        txt = subprocess.run([tool("objdump"), "-dz", f"{t}/p.elf"], check=True, capture_output=True, text=True).stdout
    out = []
    for line in txt.splitlines():
        p = line.split("\t")
        if len(p) >= 3 and re.match(r"^\s*[0-9a-f]+:$", p[0]) and "fetch packet" not in p[2]:
            out.append(Insn(int(p[0].strip()[:-1], 16), p[1], p[2].strip()))
    return out


def packets(insns: list[Insn]) -> list[list[Insn]]:
    out: list[list[Insn]] = []
    for i in insns:
        if i.par and out:
            out[-1].append(i)
        else:
            out.append([i])
    return out


def exclusive(a: Insn, b: Insn) -> bool:
    return bool(a.cond and b.cond and a.cond[1] == b.cond[1] and a.cond[0] != b.cond[0])


def packet_faults(p: list[Insn]) -> list[str]:
    bad = []
    if len(p) > 8:
        bad.append("more than 8 instructions")
    units = [i.unit for i in p if i.unit]
    bad += [f"unit .{u} used {units.count(u)} times" for u in sorted(set(units)) if units.count(u) > 1]
    mem = [i for i in p if MEM.match(i.op)]
    for t in "12":
        if sum(i.path == t for i in mem) > 1:
            bad.append(f"two loads/stores on data path T{t}")
    bad += [f"no data path given: {i.text}" for i in mem if i.path is None]
    if len(mem) > 1 and any(i.op in NONALIGNED for i in mem):
        bad.append("a nonaligned load/store together with another one")
    for side in "12":
        other = "b" if side == "1" else "a"
        x = {r for i in p if i.cross and i.side == side for r in i.reads if r[0] == other and not (MEM.match(i.op))}
        pairs = {(r[0], int(r[1:]) // 2) for r in x}
        if len(pairs) > 1:
            bad.append(f"cross path {side}X reads {sorted(x)}")
        if sum(i.cross and i.side == side for i in p) > 2:
            bad.append(f"more than two units on cross path {side}X")
    for k, a in enumerate(p):
        for b in p[k + 1:]:
            both = [r for r in a.writes if r in b.writes and a.writes[r] == b.writes[r]]
            if both and not exclusive(a, b):
                bad.append(f"two results in {both[0]} at the same time")
    n: dict[str, int] = {}
    for i in p:
        for r in i.reads:
            n[r] = n.get(r, 0) + 1
    bad += [f"{r} read {k} times" for r, k in n.items() if k > 4]
    return bad


def whole(insns: list[Insn]) -> list[str]:
    read = {i.addr for i in insns}
    lost = [f"{i.addr:#x}: {i.text} goes to code that wasn't read" for i in insns if i.op in BRANCH
            for a in i.args if re.match(r"0x[0-9a-f]+$", a) and int(a, 16) not in read]
    return lost + [f"{p[0].addr:#x}: {f}" + "".join(f"\n      {i.addr:#x} {i.text}" for i in p) for p in packets(insns) for f in packet_faults(p)]


def change(insns: list[Insn], hook: int, stub: int, size: int, back: int, before: int, may: set[str], show=None) -> list[str]:
    """The way through the change: from `before`, over the hook and its delay slots, the stub, and a few packets after the return."""
    pk = {p[0].addr: k for k, p in enumerate(packets(insns))}
    ps = packets(insns)
    bad: list[str] = []
    pending: dict[str, int] = {}                          # register: the cycle its new value can be read
    port: dict[tuple[str, int], int] = {}                 # (unit, cycle it writes in): delay slots. SPRUFE8B 3.8.2 and 3.8.12
    branch: tuple[int, int] | None = None                 # (cycle, address)
    pc, t, taken, inside, wrote = before, 0, [], False, set()
    if stub % 32 or size % 32:
        bad.append("the stub doesn't fill whole fetch packets")
    while len(taken) < 2 or t < branch_done + 4:
        if pc not in pk:
            bad.append(f"no packet starts at {pc:#x}")
            break
        p = ps[pk[pc]]
        n = max(i.cycles for i in p)
        inside = stub <= pc < stub + size
        rows = []
        for i in p:
            for r in i.reads + ([i.cond[1]] if i.cond else []):
                if pending.get(r, 0) > t:
                    rows.append(f"{r} read {pending[r] - t} cycle(s) before its new value is there")
            if i.op in ("b", "bnop", "callp", "bdec"):
                if branch:
                    rows.append("a branch in the delay slots of another one")
                elif i.cond or i.op != "b" or not re.match(r"0x", i.args[0]):
                    rows.append("not a plain branch to a fixed address")
                else:
                    branch = (t + 6, int(i.args[0], 16))
        for i in p:
            for r, d in i.writes.items():
                if pending.get(r, 0) > t + d:
                    rows.append(f"{r} written again before the earlier result has landed")
                elif pending.get(r, 0) == t + 1 + d:
                    rows.append(f"two results in {r} at the same time")
                pending[r] = t + 1 + d
                if inside:
                    wrote.add(r)
        for i in p:
            if i.unit and i.writes and not MEM.match(i.op):
                d = max(i.writes.values())
                was = port.setdefault((i.unit, t + d), d)
                if was != d and not (i.unit[0] == "M" and {was, d} == {1, 3}):   # .M has two write ports, for these two
                    rows.append(f"unit .{i.unit} delivers two results at the same time")
        if branch and t + n > branch[0]:
            rows.append("a multi-cycle instruction runs past the branch")
        rows += packet_faults(p)
        if show:
            show(t, p, rows)
        bad += [f"{pc:#x}: {r}" for r in rows]
        t += n
        if pk[pc] + 1 == len(ps):
            bad.append("runs off the end of the program")
            break
        pc = ps[pk[pc] + 1][0].addr
        if branch and t >= branch[0]:
            pc = branch[1]
            taken.append(pc)
            late = {r: c for r, c in pending.items() if c > t and r in may and len(taken) == 2}
            if late:
                bad.append(f"still on its way at the return: {late}")
            branch, branch_done = None, t
        if t > 200:
            bad.append("no way back within 200 cycles")
            break
    if taken[:2] != [stub, back]:
        bad.append(f"the branches go to {[hex(x) for x in taken]}, not to the stub and back")
    if wrote - may:
        bad.append(f"registers it must not touch: {sorted(wrote - may)}")
    return bad


def assembled(source: Path) -> bytes:
    """dsp_mic.s through GNU as: its .text"""
    with tempfile.TemporaryDirectory() as t:
        subprocess.run([tool("as"), "-march=c674x", "-o", f"{t}/s.o", str(source)], check=True)
        e = Path(f"{t}/s.o").read_bytes()
    sh, n, sx = struct.unpack_from("<I", e, 32)[0], *struct.unpack_from("<HH", e, 48)
    secs = [struct.unpack_from("<10I", e, sh + 40 * i) for i in range(n)]
    return next(e[s[4]:s[4] + s[5]] for s in secs if e[secs[sx][4] + s[0]:].split(b"\0")[0] == b".text")


STUB_REGS = {"b0", "b4", "b5", "b6", "b7"}
BEFORE = 0x1180b148                                       # a few packets before the hook, so that what is on its way there is seen


def check(image: bytes, hook: int, stub_at: int, size: int, back: int, show=None) -> list[str]:
    insns = program(image)
    for a in range(stub_at, stub_at + size, 32):          # a last word 0xe....... would be read as the header of a compact fetch packet
        secs = ais_parse(image)[0]
        w = next(struct.unpack_from("<I", x, a + 28 - s)[0] for s, x, _ in secs if s <= a < s + len(x))
        if w >> 28 == 0xe:
            return [f"{a + 28:#x} looks like a fetch packet header"]
    return whole(insns) + change(insns, hook, stub_at, size, back, BEFORE, STUB_REGS, show)


if __name__ == "__main__":
    import dsp
    img = Path(sys.argv[1]).read_bytes()
    at, x, _ = ais_parse(img)[0][-1]
    if at + len(x) > dsp.STUB_AT:                         # a program with the change in it
        def show(t, p, rows):
            for k, i in enumerate(p):
                print(f"{t if not k else '':>4}  {i.addr:#x}  {i.text:44s}{'; '.join(rows) if rows and not k else 'ok' if not k else ''}")
        faults = check(img, dsp.HOOK, dsp.STUB_AT, at + len(x) - dsp.STUB_AT, dsp.BACK, show)
    else:
        faults = whole(program(img))
    print("\n".join(faults))
    ins = program(img)
    n = [sum(a <= i.addr < a + len(x) for i in ins) for a, x, _ in ais_parse(img)[0]]
    print(f"{sys.argv[1]}: {len(packets(ins))} execute packets in {sum(map(bool, n))} of {len(n)} parts (the others are tables), {len(faults)} fault(s)")
    sys.exit(bool(faults))
