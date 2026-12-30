#!/usr/bin/env python3
"""Build a homebrew app (C sources + sdk/runtime) into an APP.BIN for the SD card.

Usage:
    python3 sdk/tools/build_app.py [--big] [--fpu] -o APP.BIN main.c [more.c more.o ...]

Put the output on the SD card as \\homebrew\\NAME.BIN (any 1-8 char name + .BIN;
the loader lists \\homebrew\\*.BIN) and start it from
MENU > SET > SD Card > Homebrew Apps (needs the loader firmware from sdk/loader/).
Requires arm-none-eabi-gcc on PATH.

--big: one 1984 KB region for code and data, with a half-screen panel (hb_gfx_open_panel) instead of
       the full-screen canvas, and no hb_malloc(). See sdk/include/hb/abi.h.
--fpu: the app's own sources are built for VFP and NEON (hard-float), and newlib's libc and libm are linked. The
       runtime stays off the FPU: part of it runs in interrupts, which don't save it.
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SDK = Path(__file__).resolve().parent.parent
RUNTIME = SDK / "runtime"
INCLUDE = SDK / "include"

APP_REGION = 0x20610000
APP_REGION_SIZE = 0x100000
APP_BIG_SIZE = 0x1f0000
APP_MAGIC = 0x31304248

CFLAGS = [
    "-mcpu=cortex-a9", "-marm", "-mfloat-abi=soft",
    "-Os", "-std=c11", "-Wall", "-Wextra",
    "-ffreestanding", "-fno-builtin", "-nostdlib", "-fno-pic",
    "-ffunction-sections", "-fdata-sections",
    f"-I{INCLUDE}",
]
FPU = ["-mcpu=cortex-a9", "-marm", "-mfloat-abi=hard", "-mfpu=neon"]
FPU_CFLAGS = [*FPU, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-ffunction-sections", "-fdata-sections", f"-I{INCLUDE}"]
RUNTIME_SOURCES = ["crt0.S", "runtime.c", "ui_dialog.c", "gfx.c", "font.c", "heap.c", "input.c", "math.c", "libc.c",
                   "audio.c", "tx.c", "wav.c"]


def build(sources: list[Path], out: Path, keep_dir: Path | None = None, big: bool = False, fpu: bool = False,
          stack: int = 0x4000, cflags: tuple[str, ...] = (), ld: Path = RUNTIME / "app.ld", leave_out: tuple[str, ...] = ()) -> bytes:
    """ld, leave_out: a linker script of the app's own, and sections of it that don't go into APP.BIN."""
    work = keep_dir or Path(tempfile.mkdtemp(prefix="hbapp-"))
    work.mkdir(parents=True, exist_ok=True)
    elf = work / "app.elf"
    region = APP_BIG_SIZE if big else APP_REGION_SIZE
    runtime = [s for s in RUNTIME_SOURCES if not (big and s == "heap.c") and not (fpu and s in ("math.c", "libc.c"))]
    objects = [RUNTIME / s for s in runtime] + sources
    base, libs = [*CFLAGS, *cflags], ["-lgcc"]
    if fpu:
        objects = []
        for s in [RUNTIME / s for s in runtime] + sources:
            if s.suffix not in (".c", ".S"):
                objects.append(s)
                continue
            ours = s.parent == RUNTIME
            flags = [*FPU, *(f for f in CFLAGS if f not in ("-mfloat-abi=soft", "-nostdlib")),
                     *(["-mgeneral-regs-only"] if s.suffix == ".c" else [])] if ours else [*FPU_CFLAGS, *cflags]
            objects.append(work / f"{s.stem}.o")
            subprocess.run(["arm-none-eabi-gcc", *flags, *(["-DHB_BIG_APP"] if big else []), "-c", str(s), "-o", str(objects[-1])], check=True)
        base, libs = [*FPU, "-nostartfiles"], ["-lm", "-lc", "-lgcc"]
    subprocess.run(
        ["arm-none-eabi-gcc", *base, *(["-DHB_BIG_APP"] if big else []), "-T", str(ld),
         f"-Wl,--defsym=HB_REGION={region:#x},--defsym=HB_STACK={stack:#x}", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments", *(["-Wl,--no-check-sections"] if leave_out else []),
         "-Wl,-Map," + str(work / "app.map"), *map(str, objects), *libs, "-o", str(elf)],
        check=True)
    subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", *(f"--remove-section={s}" for s in leave_out), str(elf), str(out)], check=True)

    image = out.read_bytes()
    magic, abi, entry, image_end = struct.unpack_from("<4I", image)
    assert magic == APP_MAGIC, f"bad header magic {magic:#x} -- .hb_header not first?"
    assert APP_REGION <= entry < APP_REGION + len(image), f"entry {entry:#x} outside the file"
    assert image_end <= APP_REGION + region, f"image end {image_end:#x} overflows region"
    print(f"{out}: {len(image)} bytes, entry {entry:#x}, "
          f"RAM footprint {image_end - APP_REGION:#x} of {region:#x}")
    return image


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--big", action="store_true", help="1984 KB for the app, half-screen panel, no heap")
    ap.add_argument("--fpu", action="store_true", help="VFP/NEON, with newlib's libm")
    ap.add_argument("--keep", type=Path, help="keep the ELF/map in this directory")
    ap.add_argument("sources", type=Path, nargs="+")
    args = ap.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    try:
        build(args.sources, args.output, args.keep, args.big, args.fpu)
    except subprocess.CalledProcessError as e:
        sys.exit(e.returncode)


if __name__ == "__main__":
    main()
