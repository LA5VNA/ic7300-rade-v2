#!/usr/bin/env python3
"""Build RADERX.BIN and, next to it, RADERX.TX (the weights for transmitting). rade_c (https://github.com/freedv/rade_c), Opus 1.6.1 and freedv-backend v2.0.0
(https://github.com/freedv/freedv-backend) are not in this repo: point $RADE_C_DIR, $OPUS_DIR and $FREEDV_BACKEND_DIR at their source trees. Nothing in them is changed; the few edits below go into
copies in the build directory.

    RADE_C_DIR=... OPUS_DIR=... FREEDV_BACKEND_DIR=... python3 sdk/examples/rade-rx/build.py -o RADERX.BIN
"""
import argparse
import json
import lzma
import os
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "tools"))
import build_app  # noqa: E402

RADE = ["rade_rx_v2", "rade_v2_ofdm", "rade_dsp", "rade_bpf", "rade_sync", "rade_dec_v2", "rade_tx_v2", "rade_enc_v2"]
WEIGHTS = ["rade_dec_v2_data", "rade_sync_data", "rade_enc_v2_data"]
OUTPUT_ROWS = 84        # 4 frames of 21 features
OPUS = ["dnn/nnet.c", "dnn/arm/nnet_neon.c", "dnn/parse_lpcnet_weights.c"]
SPEECH = ["dnn/lpcnet_enc.c", "dnn/freq.c", "dnn/burg.c", "dnn/pitchdnn.c", "dnn/lpcnet_tables.c", "celt/kiss_fft.c", "celt/celt_lpc.c",
          "celt/pitch.c", "celt/arm/pitch_neon_intr.c", "celt/arm/celt_neon_intr.c"]
OURS = ["main", "vocoder", "port", "transmit", "treble", "callsign", "overlay"]

# The decoder's weights and those for transmitting take turns in the same memory (overlay.c). The first go into
# RADERX.BIN, right after its header, the others into RADERX.TX.
OVERLAY_AT = 0x20
TX_ONLY = "*rade_enc_v2_data.o *pitchdnn_data.o *treble.o"
TX_STATE = "*transmit.o"        # its variables follow the weights: rtx_init() sets them up
RX_ONLY = "*rade_dec_v2_data.o"


def linker_script(s: str) -> str:
    def rodata(objs: str) -> str:
        return " ".join(f"{o}(.rodata .rodata.*)" for o in objs.split())
    s, n = re.subn(r"SECTIONS\n\{\n    \.text : \{\n        KEEP\(\*\(\.hb_header\)\)\n", f"""SECTIONS
{{
    .tx_only {build_app.APP_REGION + OVERLAY_AT:#x} : AT(0x40000000) {{ __overlay = .; {rodata(TX_ONLY)} . = ALIGN(32); __tx_only_end = .; }}
    .tx_state __tx_only_end (NOLOAD) : AT(0x50000000) {{ {TX_STATE}(.bss .bss.*) . = ALIGN(32); __tx_state_end = .; }}
    .text {build_app.APP_REGION:#x} : AT({build_app.APP_REGION:#x}) {{
        KEEP(*(.hb_header))
        . = {OVERLAY_AT:#x};
        {rodata(RX_ONLY)}
        . = ALIGN(32);
        __rx_only_end = .;
""", s)
    assert n == 1, "app.ld: not the layout this script knows"
    return s


def tree(var: str, probe: str) -> Path:
    p = Path(os.environ.get(var, ""))
    if not os.environ.get(var) or not (p / probe).exists():
        sys.exit(f"${var} must point at a source tree with {probe}")
    return p.resolve()


def smaller_decoder(s: str, file: Path) -> str:
    """rade_c's decoder data with the numbers of decoder4.bin.xz in it: the same network with 4-bit weights,
    two to a byte, in most layers (cgemv_a9.h runs them), retrained to give the features the original gives. The output layer, float in rade_c, has int8
    weights with a scale per output (port.c runs it). 1.1 MB in place of 1.9."""
    head, raw = lzma.decompress(file.read_bytes()).split(b"\n", 1)
    pos, out = 0, ""
    for name, (kind, count) in json.loads(head).items():
        code, size = {"<f4": ("f", 4), "i1": ("b", 1), "u1": ("B", 1)}[kind]
        v = struct.unpack_from(f"<{count}{code}", raw, pos)
        pos += count * size
        body = ",".join(f"{x:.9g}f" if "." in f"{x:.9g}" or "e" in f"{x:.9g}" else f"{x:.0f}.f" for x in v) if code == "f" else \
               ",".join(str(x - 256 if x > 127 else x) for x in v)
        if name.startswith("dec_v2_output_"):
            out += f"const {'float' if code == 'f' else 'signed char'} {name}[{count}] = {{{body}}};\n"
            continue
        s, n = re.subn(rf"(static const \w+ {name})\[\d+\] = \{{.*?\}};", lambda m: f"{m[1]}[{count}] = {{{body}}};", s, count=1, flags=re.S)
        assert n == 1, name
    assert pos == len(raw)
    s, n = re.subn(r"static const float dec_v2_output_(weights_float|bias)\[\d+\] = \{.*?\};\n", "", s, flags=re.S)
    s, m = re.subn(r"^.*\{\s*\"dec_v2_output_(weights_float|bias)\".*\n", "", s, flags=re.M)
    s, k = re.subn(r"\n[^\n]*linear_init\(&model->dec_v2_output,[^\n]*\n", "\n", s)
    assert (n, m, k) == (2, 2, 1), (n, m, k)
    return s + out + f"const int dec_v2_output_cols = {json.loads(head)['dec_v2_output_w8'][1] // OUTPUT_ROWS};\n"


def smaller_encoder(s: str) -> str:
    """rade_c's encoder data with the output layer, float there, as int8 with a scale per output (port.c runs it)."""
    got = {}
    for name in ("weights_float", "bias"):
        m = re.search(rf"static const float enc_v2_zdense_{name}\[\d+\] = \{{(.*?)\}};\n", s, flags=re.S)
        got[name] = [float(v.strip().rstrip("f")) for v in m[1].split(",") if v.strip()]
        s = s[:m.start()] + s[m.end():]
    s, m = re.subn(r"^.*\{\s*\"enc_v2_zdense_(weights_float|bias)\".*\n", "", s, flags=re.M)
    s, k = re.subn(r"\n[^\n]*linear_init\(&model->enc_v2_zdense,[^\n]*\n", "\n", s)
    w, rows = got["weights_float"], len(got["bias"])
    assert (m, k, rows, len(w) % rows) == (2, 1, 56, 0), (m, k, rows)
    table = [w[r::rows] for r in range(rows)]           # stored column by column
    scale = [max(map(abs, t)) / 127 for t in table]
    q = [str(round(v / c)) for t, c in zip(table, scale) for v in t]
    f = lambda v: ",".join(f"{x:.9e}f" for x in v)  # noqa: E731
    return s + (f"const signed char enc_v2_zdense_w8[{len(q)}] = {{{','.join(q)}}};\nconst float enc_v2_zdense_scale8[{rows}] = {{{f(scale)}}};\n"
                f"const float enc_v2_zdense_bias[{rows}] = {{{f(got['bias'])}}};\nconst int enc_v2_zdense_cols = {len(w) // rows};\n")


def callsign_code(s: str) -> str:
    """FreeDV's LDPC(112,56) parity check matrix (HRA_56_56.h) as callsign.c wants it: a word per check, bit j is set if the check covers payload bit j."""
    rows = [[int(v) for v in r.split(",")] for r in re.findall(r"\{([01, ]+)\}", s)]
    assert len(rows) == 56 and all(len(r) == 112 for r in rows), "HRA_56_56.h: not the layout this script knows"
    # callsign.c takes this for granted: check i covers parity bits i and i-1 as well
    assert all([j for j in range(56) if r[56 + j]] == [j for j in (i - 1, i) if j >= 0] for i, r in enumerate(rows)), "HRA_56_56.h: another code"
    return "static const uint64_t code_row[56] = {" + ", ".join(f"{sum(b << j for j, b in enumerate(r[:56])):#x}ull" for r in rows) + "};\n"


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-o", "--output", type=Path, required=True)
    ap.add_argument("--keep", type=Path, default=HERE / "build", help="build directory")
    ap.add_argument("--define", action="append", default=[], help="NAME=VALUE for main.c and vocoder.c")
    a = ap.parse_args()
    rade, opus, work = tree("RADE_C_DIR", "src/rade_rx_v2.c") / "src", tree("OPUS_DIR", "dnn/vec_neon.h"), a.keep.resolve()
    code = tree("FREEDV_BACKEND_DIR", "src/pipeline/HRA_56_56.h") / "src/pipeline/HRA_56_56.h"
    work.mkdir(parents=True, exist_ok=True)
    (work / "callsign_code.h").write_text(callsign_code(code.read_text()))

    # Opus' int8 loops -> ours
    s = (opus / "dnn/vec_neon.h").read_text()
    start, end = s.index("static inline void cgemv8x4("), s.rindex("#endif")
    (work / "vec_neon.h").write_text(s[:start] + (HERE / "cgemv_a9.h").read_text() + s[end:])
    (work / "vec.h").write_text((opus / "dnn/vec.h").read_text())       # it includes vec_neon.h from its own directory
    (work / "nnet_arch.h").write_text((opus / "dnn/nnet_arch.h").read_text())
    (work / "nnet_neon.c").write_text((opus / "dnn/arm/nnet_neon.c").read_text())
    # the weight files switch the float copies of the weights back on, and would then use those
    for w in WEIGHTS:
        s = (rade / f"{w}.c").read_text()
        s, n = re.subn(r"^#undef DISABLE_DEBUG_FLOAT$", "", s, flags=re.M)
        assert n == 1, f"{w}.c: not the layout this script knows"
        if w == "rade_dec_v2_data":
            s = smaller_decoder(s, HERE / "decoder4.bin.xz")
        if w == "rade_enc_v2_data":
            s = smaller_encoder(s)
        (work / f"{w}.c").write_text(s)
    s = (opus / "dnn/pitchdnn_data.c").read_text()
    (work / "pitchdnn_data.c").write_text(re.sub(r"^#undef DISABLE_DEBUG_FLOAT$", "", s, flags=re.M))
    # weights of half the size are 4-bit ones; subias (which only x86 uses) says so from then on
    s = (opus / OPUS[2]).read_text()
    s, n = re.subn(r"if \(\(layer->weights = \(const opus_int8\*\)find_array_check\(arrays, weights, (SPARSE_BLOCK_SIZE\*total_blocks|nb_inputs\*nb_outputs)\*sizeof\(layer->weights\[0\]\)\)\) == NULL\) return 1;",
                   r"if ((layer->weights = (const opus_int8*)find_array_check(arrays, weights, \1)) == NULL) {\n"
                   r"        if ((layer->weights = (const opus_int8*)find_array_check(arrays, weights, \1/2)) == NULL) return 1;\n        layer->subias = NULL;\n      }", s)
    assert n == 2, f"{OPUS[2]}: not the layout this script knows"
    (work / "parse_lpcnet_weights.c").write_text(s)
    # RADE V2's decoder has layers of up to 1792 inputs, more than Opus' own buffer takes: rade_c's cmake/PatchOpus.cmake makes the same change
    s, n = re.subn(r"^#define MAX_CONV_INPUTS_ALL .*$", "#define MAX_CONV_INPUTS_ALL 2048", (opus / OPUS[0]).read_text(), flags=re.M)
    assert n == 1, f"{OPUS[0]}: not the layout this script knows"
    (work / "nnet.c").write_text(s)
    s = (work / "nnet_arch.h").read_text()
    s, n = re.subn(r"\b(sparse_)?cgemv8x4\((out, linear->weights,[^;]*)\);", r"{ if (linear->subias) \1cgemv8x4(\2); else \1cgemv4_8x4(\2); }", s)
    assert n == 2, "nnet_arch.h: not the layout this script knows"
    (work / "nnet_arch.h").write_text(s)
    s = (rade / "rade_dec_v2.c").read_text()
    s, n = re.subn(r"compute_generic_dense\(&model->dec_v2_output, (\w+), (\w+), ACTIVATION_LINEAR, arch\);", r"dec_v2_output_int8(\1, \2);", s)
    assert n == 1, "rade_dec_v2.c: not the layout this script knows"
    (work / "rade_dec_v2.c").write_text(s.replace("void rade_init_decoder_v2(", "void dec_v2_output_int8(float *out, const float *in);\n\nvoid rade_init_decoder_v2(", 1))

    s = (rade / "rade_enc_v2.c").read_text()
    s, n = re.subn(r"compute_generic_dense\(&model->enc_v2_zdense, (\w+), (\w+), ACTIVATION_LINEAR, arch\);", r"enc_v2_zdense_int8(\1, \2);", s)
    assert n == 1, "rade_enc_v2.c: not the layout this script knows"
    (work / "rade_enc_v2.c").write_text(s.replace("void rade_init_encoder_v2(", "void enc_v2_zdense_int8(float *out, const float *in);\n\nvoid rade_init_encoder_v2(", 1))

    inc = [f"-I{p}" for p in (work, HERE, opus, opus / "dnn", opus / "celt", opus / "include", opus / "silk", rade)]   # both have a kiss_fft.h
    flags = ["arm-none-eabi-gcc", *build_app.FPU, "-O3", "-std=gnu11", "-w", "-funsafe-math-optimizations", "-ffunction-sections",
             "-fdata-sections", "-include", str(HERE / "config.h"), "-DHAVE_CONFIG_H",
             f"-ffile-prefix-map={rade}=rade_c/src", f"-ffile-prefix-map={opus}=opus", f"-ffile-prefix-map={work}=build", *inc]     # assert() names the file
    todo = [(work if n in ("rade_dec_v2", "rade_enc_v2") else rade) / f"{n}.c" for n in RADE] + [work / f"{w}.c" for w in WEIGHTS] + [work / "pitchdnn_data.c"] + [opus / p for p in SPEECH] + [work / "nnet.c", work / "nnet_neon.c", work / "parse_lpcnet_weights.c"]
    objs = [work / f"{p.stem}.o" for p in todo]
    with ThreadPoolExecutor(4) as pool:
        list(pool.map(lambda po: subprocess.run([*flags, "-c", str(po[0]), "-o", str(po[1])], check=True), zip(todo, objs)))
    ld = work / "app.ld"
    ld.write_text(linker_script((build_app.RUNTIME / "app.ld").read_text()))
    build_app.build([*(HERE / f"{n}.c" for n in OURS), *objs], a.output, work, big=True, fpu=True, stack=0x10000, ld=ld, leave_out=(".tx_only",),
                    cflags=("-funsafe-math-optimizations", "-DHAVE_CONFIG_H", "-include", str(HERE / "config.h"), *(f"-D{d}" for d in a.define), *inc))
    # the app checks what it has read against these
    tx = work / "tx_only.bin"
    subprocess.run(["arm-none-eabi-objcopy", "-O", "binary", "--only-section=.tx_only", str(work / "app.elf"), str(tx)], check=True)
    t, b = tx.read_bytes(), bytearray(a.output.read_bytes())
    nm = subprocess.run(["arm-none-eabi-nm", str(work / "app.elf")], check=True, capture_output=True, text=True).stdout
    sym = {f[2]: int(f[0], 16) for f in (line.split() for line in nm.splitlines()) if len(f) == 3}
    room = sym["__rx_only_end"] - sym["__overlay"]
    used = sym["__tx_state_end"] - sym["__overlay"]
    assert len(t) <= used <= room, f"transmitting needs {used} bytes, more than the decoder's weights take ({room})"
    rx = bytes(b[OVERLAY_AT:OVERLAY_AT + used])
    at = sym["g_overlay_sums"] - build_app.APP_REGION
    assert b[at:at + 16] == struct.pack("<4I", 0x5355424f, 0, 0, 0), "overlay.c: no place for the sums"
    struct.pack_into("<4I", b, at, *(v for x in (rx, t) for v in (len(x), sum(struct.unpack(f"<{len(x) // 4}I", x)) & 0xffffffff)))
    a.output.write_bytes(b)
    a.output.with_suffix(".TX").write_bytes(t)
    print(f"{a.output.with_suffix('.TX')}: {len(t)} bytes, {used} with its variables, of {room} there is room for")


if __name__ == "__main__":
    main()
