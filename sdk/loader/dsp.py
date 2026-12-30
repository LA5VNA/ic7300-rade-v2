"""The microphone for apps while they transmit: a 112-byte change to the DSP Program of firmware 1.42 (DSP Program 3.11).

An app transmits the way the radio's voice memory does. The DSP program then mutes the microphone before the point where
the Main CPU's audio (DX_REC R) is taken, so an app gets its own signal back instead of speech. patch() adds a stub that
gives the CPU the microphone as long as that mute is on. What goes to the transmitter is not touched, nor anything else
the DSP does. dsp_mic.s explains the stub; STUB below is that file assembled with GNU as (binutils 2.43, tic6x-none-elf), so nobody needs
a TI toolchain. dsp_check.py checks the result, and needs GNU as and objdump.

The change is made to the DSP Program inside the update file, taken from the user's own copy of the firmware. The
patched program calls itself 3.13. That is what makes the radio's updater write it (it writes a component when the file's version differs from
the running one), and what makes the updater write the original back when a stock file is used later.
"""

from __future__ import annotations

import hashlib
import struct
import sys
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[2] / "tools"), str(Path(__file__).resolve().parents[2] / "tools" / "dsp")]
from ais2elf import parse as ais_parse  # noqa: E402
from icom_fw.dsp_chunks import extract  # noqa: E402
from icom_fw.lzss import compress  # noqa: E402
import dsp_check  # noqa: E402

VERSION = b"3.13"                # 3.12 had two loads on one data path in the stub's first packet, and gave no sound
STOCK_MD5 = "89eb8e8c58d5d2a37e6f7286872dd40b"      # of the DSP Program, decompressed

HOOK = 0x1180b16c               # ldw *+b15(72),b4: becomes the branch to the stub
HOOK_WORD = 0x023e42e6
BACK = 0x1180b18c
STUB_AT = 0x118325a0            # right after the last section, in RAM nothing uses
VERSION_AT = 0x118252c0         # "3110" in what the DSP answers when asked who it is
STUB = bytes.fromhex(
    "e6423e0266023000e7623d032a50db02eac08802e602940200000000523a0102"
    "0abf0300e602900302ae9802aa991903ea991f030000000002ae980200400000"
    "db1f903212f8ff0f1aa29c0200400000f6029002000000000000000000000000"
)


def _branch(word: int, at: int, to: int) -> int:
    return word & ~(0x1fffff << 7) | ((to - (at & ~31)) >> 2 & 0x1fffff) << 7


def patch(image: bytes) -> bytes:
    """The DSP Program with the stub in it: same size, nothing moved."""
    if hashlib.md5(image).hexdigest() != STOCK_MD5:
        raise ValueError("not the DSP Program 3.11 of firmware 1.42")
    sections, _, _, end = ais_parse(image)
    d = bytearray(image)

    def off(addr: int) -> int:
        return next(o + addr - s for s, x, o in sections if s <= addr < s + len(x))

    addr, data, at = sections[-1]
    assert addr + len(data) == STUB_AT and at + len(data) + 8 == end
    assert struct.unpack_from("<I", d, off(HOOK))[0] == HOOK_WORD
    assert d[off(VERSION_AT):off(VERSION_AT) + 4] == b"3110" and d[-8:] == b"31101070"
    assert set(d[end:-8]) == {0xff}

    code = bytearray(STUB)
    back = [i for i in range(0, len(code), 4) if struct.unpack_from("<I", code, i)[0] & 0x7e == 0x12]
    assert len(back) == 1
    struct.pack_into("<I", code, back[0], _branch(struct.unpack_from("<I", code, back[0])[0], STUB_AT + back[0], BACK))
    struct.pack_into("<I", d, off(HOOK), _branch(0x10, HOOK, STUB_AT))
    d[off(VERSION_AT) + 2] = d[-6] = VERSION[3]
    struct.pack_into("<I", d, at - 4, len(data) + len(code))        # the section's length
    out = bytes(d[:at + len(data)]) + bytes(code) + bytes(d[end - 8:end]) + bytes(d[end + len(code):])
    assert len(out) == len(image)
    ais_parse(out)
    return out


def patch_container(dat: bytes) -> bytes:
    """An update file with the patched DSP Program: its compressed data, length, MD5 and version."""
    old = extract(dat)[0]
    image = patch(old.decompressed)
    if dsp_check.assembled(Path(__file__).with_name("dsp_mic.s"))[:len(STUB)] != STUB:
        raise ValueError("STUB isn't dsp_mic.s assembled")
    faults = dsp_check.check(image, HOOK, STUB_AT, len(STUB), BACK)
    if faults:
        raise ValueError("the changed DSP Program breaks the processor's rules:\n" + "\n".join(faults))
    new = compress(image)
    out = bytearray(dat[:old.file_offset]) + new + hashlib.md5(new).digest() + dat[old.file_offset + old.compressed_size + 16:]
    assert out[4:8] == b"3.11"
    out[4:8] = VERSION
    struct.pack_into("<I", out, 0x14, len(new))
    before, after = extract(dat), extract(bytes(out))
    assert after[0].md5_ok and after[0].decompressed == patch(old.decompressed)
    assert all(a.md5_ok and a.compressed == b.compressed for a, b in zip(after[1:], before[1:]))
    return bytes(out)
