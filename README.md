# IC-7300 RADE V2

**RADE V2 digital voice on the Icom IC-7300, inside the radio itself.** Receive and send
[RADE V2](https://github.com/drowe67/radae), FreeDV's neural digital voice, with the radio's own
microphone and speaker and no computer. It is an app on the SD card, under a loader that is
installed once as a firmware update.

**License:** MIT, with exceptions listed in [NOTICE](NOTICE) — see [LICENSE](LICENSE).
**Author:** Steinar Aanesland (LA5VNA), in collaboration with Claude (Anthropic).
**Repository:** https://github.com/LA5VNA/ic7300-rade-v2
**Version:** v1.0 (30.12.2026) — see [CHANGELOG.md](CHANGELOG.md)

> [!CAUTION]
> **Installing this can destroy your radio. You do it at your own risk.**
>
> - It has been tried on **one** radio only: into a dummy load, and, with an earlier build of `RADERX`, in one two-way contact on 80 m.
> - Installing replaces the firmware of the main processor **and** the program of the radio's DSP. If the power
>   fails while the DSP is written, the DSP may be left without a program. Icom's own file then probably doesn't
>   repair it, and the radio needs a workshop.
> - A main firmware that doesn't start can't be replaced from the SD card either. Nobody has shown a way to restore
>   such a radio (see [Scope](EMULATOR_AND_SDK.md#scope)).
> - **Not affiliated with, endorsed by or supported by Icom.** "Icom" and "IC-7300" are trademarks of Icom Inc.
> - You need your own copy of Icom's firmware file. No Icom firmware and no finished firmware file is in this
>   repository. Please don't share the ones you build: they contain Icom's program.
> - **Don't share a built `RADERX.BIN` either.** It contains the table for call signs from FreeDV, and we don't know which license applies to
>   that table (see [CREDITS.md](CREDITS.md#fetched-by-you-and-built-into-the-apps)). Point others to this repository, so that they build their own.

---

## Provenance and license notice

This repository is a **fork of [jeskko/ic7300-homebrew](https://github.com/jeskko/ic7300-homebrew)** by
Jarkko Vääräniemi, with its whole history. The reverse engineering, the emulator, the loader and the app
SDK that everything here stands on are that project's work. RADE is David Rowe's work, `rade_c` is the FreeDV
team's, and the speech analysis is from Opus.

The additions were written with [Claude Code](https://claude.com/claude-code) (Anthropic), and directed and
tried on the radio by Steinar Aanesland (LA5VNA). They are under the **MIT license**, like ic7300-homebrew.

All upstream authors are credited below, in [CREDITS.md](CREDITS.md) and in the source files. Their copyright
and license notices are preserved.

> THE SOFTWARE IS PROVIDED "AS IS", **WITHOUT WARRANTY OF ANY KIND**, express or implied.
> See [LICENSE](LICENSE) for the full text.

---

## Parts

| Part | Description | Origin / credit |
|------|-------------|-----------------|
| [`sdk/examples/rade-rx/`](sdk/examples/rade-rx/) | `RADERX`: the RADE V2 app, both ways | LA5VNA. Modem, encoder and decoder are [rade_c](https://github.com/freedv/rade_c) (Peter B Marks, David Rowe and the FreeDV team); speech analysis from [Opus](https://opus-codec.org/) |
| [`sdk/examples/mictest2/`](sdk/examples/mictest2/) | `MICTEST2`: measures whether apps get the microphone. Never transmits by itself | LA5VNA |
| [`sdk/loader/`](sdk/loader/) | The loader: puts "Homebrew Apps" in the radio's menu and starts apps from the SD card | Jarkko Vääräniemi; transmitter, PTT and larger apps by LA5VNA |
| [`sdk/loader/dsp.py`](sdk/loader/dsp.py), `dsp_mic.s`, `dsp_check.py` | The change to the DSP program (3.13) that gives apps the microphone, and the check that refuses a faulty one | LA5VNA |
| [`sdk/`](sdk/) | The SDK for writing apps in C, with examples | Jarkko Vääräniemi; [transmitting](sdk/api/transmit.md) by LA5VNA |
| [`qemu-machine/`](qemu-machine/) | The emulator that runs the radio's firmware on a computer | Jarkko Vääräniemi, on [QEMU](https://www.qemu.org/); some fixes by LA5VNA |
| [`emu/`](emu/), [`tools/`](tools/), [`notes/`](notes/) | A smaller emulator, firmware tools and the reverse-engineering notes | Jarkko Vääräniemi; small additions to the notes by LA5VNA |

---

## Features

- **Receives RADE V2** and speaks it through the radio's own speaker, with sync, SNR, frequency offset and the other station's call sign on the screen
- **Sends RADE V2** from the radio's own microphone, only while PTT (or the radio's TRANSMIT key) is on
- **Your call sign goes out with the speech**, in the format FreeDV uses. RADERX **doesn't transmit** before you have set your own call sign
- **Stops by itself** after 6 minutes, and when the frequency changes
- **A vocoder small enough for the radio**, trained to sound like FARGAN. The signal on the air is untouched
- **A build that checks itself:** a change to the DSP program that breaks the processor's rules is refused
- **An emulator**, so that apps are tried on a computer before they touch a radio

### What has been tried

All of it on one IC-7300 with firmware 1.42, and with DSP program 3.13 as this repository builds it.

**This build**, `RADERX.BIN` `f07c3fbf` and `MICTEST2.BIN` `a8e5c16e` (the first digits of the checksums below), on 31 December 2026, into a
dummy load at the lowest power. All of this worked:

- `MICTEST2`: `RESULT 4: CHANGE WORKS`
- RADE V2 speech
- EXIT while PTT is held
- ten quick presses of PTT
- 2 minutes of speech without a break
- the call sign: `LA5VNA` was received with another radio and shown in FreeDV

**An earlier build**, on 30 December 2026: the radio's own voice recorder, ordinary receive, ordinary SSB, the microphone test, and RADE V2
speech into a dummy load. The same day (UTC) the radio had a two-way RADE V2 contact on 80 m with a German station, with its own microphone.
That was `RADERX` as it was before the stricter call sign check.

Not tried on a radio:

- any other radio, or another regional version
- sending on the air on other bands than 80 m
- installing 3.13 straight over Icom's own firmware. This radio had the faulty 3.12 in between, and that one was installed over Icom's
- going back to Icom's firmware from 3.13
- what happens if the power fails while installing
- this build of `RADERX` with an antenna. The contact on 80 m was with the earlier one

---

## Requirements

**To build:**

- Linux (tried on Ubuntu 24.04, also under WSL)
- `git`, Python 3.10 or newer, a C compiler, `make`, `tar`, `xz`
- `arm-none-eabi-gcc` with newlib. The checksums below are with version 13.2.1; another version gives other, equally valid files
- Your own copy of Icom's firmware 1.42, `7300_142.dat`

**To install:**

- An IC-7300 with firmware 1.42
- A steady 13.8 V supply (a battery in parallel is a good idea)
- A 50 ohm dummy load for 100 W
- An SD card, and a second one with Icom's own `7300_142.dat`: that is the way back

---

## Building

**1. This repository, and your own `7300_142.dat`** (SHA-256 `8cf5324a126f105cd2307c30b191b9dd8183f86b2c8bf229e61bf9a6a8c32f32`):

```sh
git clone https://github.com/LA5VNA/ic7300-rade-v2.git
mkdir ic7300-rade-v2/firmware ic7300-rade-v2/deps ic7300-rade-v2/out
cp /path/to/7300_142.dat ic7300-rade-v2/firmware/
cd ic7300-rade-v2
```

**2. Sources by others**, in `deps/`: [rade_c](https://github.com/freedv/rade_c) v2.0.0,
[freedv-backend](https://github.com/freedv/freedv-backend) v2.0.0 (only one table from it is used),
[Opus 1.6.1](https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz) and
[GNU binutils 2.43](https://ftp.gnu.org/gnu/binutils/binutils-2.43.tar.xz). Put the two archives in `deps/`, and then:

```sh
git clone --branch v2.0.0 --depth 1 https://github.com/freedv/rade_c.git deps/rade_c
git clone --branch v2.0.0 --depth 1 https://github.com/freedv/freedv-backend.git deps/freedv-backend
echo "6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1  deps/opus-1.6.1.tar.gz
b53606f443ac8f01d1d5fc9c39497f2af322d99e14cea5c0b4b124d630379365  deps/binutils-2.43.tar.xz" | sha256sum -c
tar -xf deps/opus-1.6.1.tar.gz -C deps
tar -xf deps/binutils-2.43.tar.xz -C deps
```

**3. An assembler for the DSP's processor**, which the build uses to check the change to the DSP program. It takes a few minutes:

```sh
mkdir deps/build-tic6x
env -C deps/build-tic6x ../binutils-2.43/configure --target=tic6x-none-elf --prefix="$PWD/deps/tic6x" \
    --disable-gdb --disable-ld --disable-gprofng --disable-nls --disable-werror MAKEINFO=true
make -C deps/build-tic6x -j4 MAKEINFO=true
make -C deps/build-tic6x install MAKEINFO=true
```

**4. The firmware file and the apps:**

```sh
export TIC6X_BINUTILS="$PWD/deps/tic6x/bin" RADE_C_DIR="$PWD/deps/rade_c" OPUS_DIR="$PWD/deps/opus-1.6.1" FREEDV_BACKEND_DIR="$PWD/deps/freedv-backend"
python3 sdk/loader/build.py --tx-mic firmware/7300_142.dat out/7300_313.dat
python3 sdk/examples/rade-rx/build.py -o out/RADERX.BIN
python3 sdk/tools/build_app.py -o out/MICTEST2.BIN sdk/examples/mictest2/main.c
sha256sum out/*
```

You should get:

```
44a443edd74081e7af98f8f0479ff7ff78912b886cc41619333ddb44264681f6  out/7300_313.dat
a8e5c16e16e678206d9bd09ae3b4b9a3b5863d24202a35375c99d73fc3af336e  out/MICTEST2.BIN
f07c3fbfe1c06dbbfee592898304c1ba8d1768fe294739cd973565f131c46e08  out/RADERX.BIN
46244110ee22b3f08586a5f0a1f5ab9c7b076d9f5641fd1b1d6232a627553abe  out/RADERX.TX
```

The first file is Icom's firmware with changes, and `RADERX.BIN` contains a table with an unclear license. Both are yours to install, not to pass on.

---

## Installing

Read all of it first. Stop at the first thing that isn't as described.

1. **Save your settings:** MENU > SET > SD Card > Save Setting. Copy the whole card to a computer. Don't touch Format.
2. **Look at the versions:** MENU > SET > Others > Information > Version. This was made for Main CPU 1.42, DSP Program 1.07, DSP Data 1.00,
   FPGA 1.13 and Front CPU 1.01. If yours shows anything else, stop: install Icom's own 1.42 first.
3. **Copy to the card:** `7300_313.dat` to the folder `IC-7300`, and no other `.dat` file beside it. `RADERX.BIN`, `RADERX.TX` and
   `MICTEST2.BIN` to a folder `homebrew`. Compare the checksums of the files *on the card* with those you built.
4. **Your call sign:** make a text file `homebrew\RADERX.TXT` with one line, your own call sign: `CALL=` and then the call sign.
   RADERX doesn't transmit without it. In Notepad, save the file as UTF-8 or ANSI, not as "UTF-8 with BOM": then RADERX doesn't find the
   line, and says `NO CALL= LINE`. The name must not be `RADERX.TXT.txt`; Windows may hide the last `.txt`.
5. **Prepare the radio:** antenna and microphone off, dummy load on, steady supply. Turn the radio off and on.
6. **Install:** MENU > SET > SD Card > Firmware Update, choose `7300_313`, and hold the last YES until the screen changes (about 6 seconds).
   **From then on, never cut the power until the frequency display is back.** The radio must say `Updating DSP/FPGA firmware` on the way,
   then `Firmware updating has completed`, and it starts again by itself.
7. **Check:** no red box at power-on. `DSP/FPGA firmware is wrong version` means the DSP program is not 3.13: don't transmit, and install
   once more. The version screen looks as before; 3.13 is a number the radio uses internally.

If the progress stops before `Firmware updating has completed`, don't turn the radio off while anything still moves. We know no tested way
out of that situation; ask an Icom workshop before you cut the power.

### Trying it

In this order. Dummy load, lowest RF power, a frequency well inside an amateur band. The first two don't transmit.

1. **The radio's own voice recorder** (VOICE, REC), without PTT. REC Level must follow your voice, and the recording must have sound. If not, go no further.
2. **Ordinary receive:** SSB, CW and AM sound as before.
3. **Ordinary SSB** into the dummy load: TX goes off when you let PTT go, the power follows your voice.
4. **`MICTEST2`**, from MENU > SET > SD Card > Homebrew Apps, with MENU > SET > Connectors > MOD Input > DATA OFF MOD at `MIC`. START, talk for
   10 seconds, then hold PTT and talk for 8 seconds. It must say `DSP 3.13` and `RESULT 4: CHANGE WORKS`.
5. **`RADERX`, receiving:** USB on all bands, also on 160, 80 and 40 m: RADE always uses USB. DATA off, a filter of at least 2.4 kHz, NR, notch and COMP off. Your call sign must be at the bottom right.
6. **`RADERX`, sending:** hold PTT, wait for the red `TX`, and talk. Peaks at `MIC` of 30-80 % are right. A second receiver with FreeDV (RADE V2) tells how it sounds.

> [!TIP]
> **Do you hear the digital sound in the speaker while you transmit?** Turn MONI off under FUNCTION, or turn the monitor level all the way down.
> (Tried on the radio.)

> [!NOTE]
> **The radio's meter shows the S scale while you transmit with RADERX.** Don't read it as an S value. If it is almost at the top, turn MIC Gain down.
> (Seen on one radio.)

**Be ready to turn the radio off** if it goes on transmitting after you let PTT go. An app is only in memory: off and on removes it.

### Going back to Icom's firmware

Install Icom's own `7300_142.dat` the same way (points 5 and 6), with the same steady supply. The DSP program must be written back too, so
`Updating DSP/FPGA firmware` must show again. Then Homebrew Apps is gone from the menu. Load your settings from the card if any are missing.

That the radio chooses to write the DSP program back is shown in the firmware's code and in the emulator, not on a radio. It takes a radio
that starts and has a working menu. If the radio doesn't start, don't try many times; ask an Icom workshop.

### Known problems

- **Never use DSP program 3.12**, from earlier work on this. It loses all microphone sound, in the radio's own voice recorder too. `dsp_check.py` refuses to build it.
- **The QUICK button** on the Homebrew Apps row and on the rows of the app list can offer Edit, Clear and Default entries that don't belong there. Don't use them.
  Upstream has fixed it since (`5c8b9a2`, `e1909ff`, found by Cristiano IZ0IEN).
- **This is based on upstream commit `84fb65b`**, which is what ran on the radio. The 19 commits upstream has made after it are not here, and haven't been tried with this.
- **An over can be silent** if PTT is pressed in the very moment the app opens or closes the microphone. Let go and press again.
- In the emulator about 1 of 10 starts hang, with Icom's own firmware too. Whether a real radio can do that is not known. If it happens when the
  update is finished: off, wait 10 seconds, on.
- **The tuning dial works while the app runs.** The app stops transmitting when the frequency changes.

---

## Documentation

| File | Contents |
|------|----------|
| [`sdk/examples/rade-rx/README.md`](sdk/examples/rade-rx/README.md) | RADERX: use, messages on the screen, how it works |
| [`sdk/api/transmit.md`](sdk/api/transmit.md) | Transmitting from apps, PTT and the microphone |
| [`sdk/loader/README.md`](sdk/loader/README.md) | The loader and the change to the DSP program |
| [`EMULATOR_AND_SDK.md`](EMULATOR_AND_SDK.md) | The emulator and the SDK: ic7300-homebrew's own README |
| [`sdk/README.md`](sdk/README.md) | Writing your own apps |
| [`notes/status.md`](notes/status.md) | Where the reverse engineering stands |
| [`CREDITS.md`](CREDITS.md) | Who made what, versions and licenses |
| [`CHANGELOG.md`](CHANGELOG.md) | Concise change log |

---

## License

ic7300-homebrew and the additions in this repository are free software under the **MIT license**. The full text is in
[LICENSE](LICENSE).

[NOTICE](NOTICE) lists the exceptions: the QEMU patches (GPL-2.0-or-later), material that belongs to Icom, and the
work derived from RADE, `rade_c`, Opus and LibriSpeech. The license texts are in [`LICENSES/`](LICENSES/) and beside
the code. Don't pass on a built `RADERX.BIN`: we don't know which license applies to the table for call signs in it
(see [CREDITS.md](CREDITS.md#fetched-by-you-and-built-into-the-apps)).

---

## Credits and acknowledgements

- **ic7300-homebrew** — Jarkko Vääräniemi ([jeskko](https://github.com/jeskko)): the reverse engineering, the emulator, the loader and the SDK
- **RADE** — David Rowe, with Jean-Marc Valin: the design and the trained models
- **rade_c** — Peter B Marks, David Rowe, Amazon (Jan Büthe), Mooneer Salem and the FreeDV team: RADE V2 in C
- **freedv-backend** — Mooneer Salem: the format for call signs
- **codec2** — David Rowe: the error-correcting code for call signs is found there first
- **Opus, LPCNet and FARGAN** — Xiph.Org, Jean-Marc Valin, Mozilla, Amazon and the other Opus authors: the speech analysis, the neural network code, and the vocoder ours learnt from
- **LibriSpeech** — Vassil Panayotov and the LibriVox volunteers: the speech the networks were trained on (CC BY 4.0)
- **QEMU** — Fabrice Bellard and the QEMU contributors
- **slowrx** — Oona Räisänen: SSTV timings, used by ic7300-homebrew's SSTV app
- **IC-7300 RADE V2** — designed and developed by Steinar Aanesland (LA5VNA) in collaboration with Claude (Anthropic)

The full list, with versions and licenses, is in [CREDITS.md](CREDITS.md).

---

*Copyright (C) 2026 Steinar Aanesland (LA5VNA): the additions in this repository.*
*Copyright (C) 2026 Jarkko Vääräniemi: ic7300-homebrew.*
*Portions Copyright (C) David Rowe, Peter B Marks, Mooneer Salem, the Opus authors and other upstream authors.*
