# Credits

Almost everything that makes RADE V2 on the IC-7300 possible was made by others. This is who, what, and on which terms.
Licence texts: [LICENSE](LICENSE), [NOTICE](NOTICE), [`LICENSES/`](LICENSES/) and the `.LICENSE` files beside the code.

## In this repository

| What | Who | Version | Licence | What we changed |
|---|---|---|---|---|
| [ic7300-homebrew](https://github.com/jeskko/ic7300-homebrew): the reverse engineering, the emulator, the loader, the app SDK, nearly all the notes | Jarkko Vääräniemi | commit `84fb65b`, with its whole history | MIT; exceptions in [NOTICE](NOTICE) | Transmitting, PTT, the microphone, larger apps, the DSP change, the RADE V2 app, fixes in the emulator |
| Patches to [QEMU](https://www.qemu.org/) (`qemu-machine/patches/`), from ic7300-homebrew | Jarkko Vääräniemi; QEMU is by Fabrice Bellard and the QEMU contributors | QEMU 11.1.1 (fetched by `setup.sh`, not here) | GPL-2.0-or-later | Nothing |
| SSTV mode timings and VIS codes (`sdk/examples/sstv-rx/`), from ic7300-homebrew | Oona Räisänen ([slowrx](https://github.com/windytan/slowrx)), via [slowrx-cli](https://github.com/sgarriga/slowrx-cli) | | ISC: [`LICENSES/slowrx.txt`](LICENSES/slowrx.txt) | Nothing in them |
| `decoder4.bin.xz`: the weights of RADE V2's decoder | David Rowe trained them ([radae](https://github.com/drowe67/radae)); [rade_c](https://github.com/freedv/rade_c) by Peter B Marks, David Rowe and the FreeDV team has them in the form we started from | rade_c v2.0.0 (`9d7a950`) | BSD 2-Clause: [`decoder4.LICENSE`](sdk/examples/rade-rx/decoder4.LICENSE), [`LICENSES/radae.txt`](LICENSES/radae.txt) | Made smaller (4 and 8 bits) and retrained to give the same features as the original, on LibriSpeech |
| `cgemv_a9.h`: inner loops of the neural networks | David Rowe, Mozilla, Octasic Inc., Jean-Marc Valin ([Opus](https://opus-codec.org/), `dnn/vec_neon.h`) | Opus 1.6.1 | BSD 2-Clause, at the top of the file | Other loops for the Cortex-A9, and weights of 4 bits |
| `vocoder_net.h`, `treble_net.h`: the weights of our own two small networks | Trained for this app. The speech is [LibriSpeech](https://www.openslr.org/12) dev-clean, by Vassil Panayotov, with thanks in its README to Daniel Povey, Guoguo Chen, Sanjeev Khudanpur and the LibriVox volunteers who read it. The vocoder learnt to sound like FARGAN, the neural vocoder in Opus (below) | | MIT for the weights; the speech is [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | The speech itself is not here |

The idea behind the vocoder, computing speech from harmonics and noise that a small network controls, is from
DDSP (Engel et al., 2020). No code of theirs is used.

## Fetched by you, and built into the apps

These notices belong with a built `RADERX`. But don't pass on a built `RADERX.BIN`: it contains the table in the last row, and we don't know which licence applies to it.

| What | Who | Version | Licence |
|---|---|---|---|
| [rade_c](https://github.com/freedv/rade_c): RADE V2's modem, encoder, decoder and synchronisation in C | Peter B Marks, David Rowe, Amazon (Jan Büthe), Mooneer Salem and the FreeDV team | v2.0.0 (`9d7a950`) | BSD 2-Clause |
| [radae](https://github.com/drowe67/radae): RADE itself, its design and its trained models | David Rowe, with Jean-Marc Valin | The models in rade_c | BSD 2-Clause: [`LICENSES/radae.txt`](LICENSES/radae.txt) |
| [Opus](https://opus-codec.org/): LPCNet's speech analysis, pitch network, neural network code | Xiph.Org, Skype Limited, Octasic, Jean-Marc Valin, Timothy B. Terriberry, CSIRO, Gregory Maxwell, Mark Borgerding, Erik de Castro Lopo, Mozilla, Amazon | 1.6.1 | BSD 3-Clause: [`LICENSES/opus.txt`](LICENSES/opus.txt) |
| [freedv-backend](https://github.com/freedv/freedv-backend): the table (`HRA_56_56.h`) of the error-correcting code for call signs, and the `rade_text` format, for which `callsign.c` is our own code | Mooneer Salem. The table is older: it is in David Rowe's [codec2](https://github.com/drowe67/codec2) (`HRA_56_56`), in a file made there in 2017 | v2.0.0 (`43761e3`) | BSD 2-Clause, as the file in freedv-backend says. codec2 is LGPL-2.1. We don't know which applies to the table, so it is not in this repository |

Papers: D. Rowe and J.-M. Valin, [RADE: A Neural Codec for Transmitting Speech over HF Radio Channels](https://arxiv.org/abs/2505.06671), 2025. D. Rowe,
[A Narrowband, Low-Delay Radio Autoencoder for Speech over HF Radio with Emergent Pilots](https://arxiv.org/abs/2612.38097), 2026 (RADE V2).
[FARGAN](https://arxiv.org/abs/2405.21069), 2024.

The firmware for the radio is Icom's. You supply it yourself.

## Used while making this, not included

| What | Who | For what | Licence |
|---|---|---|---|
| [LibriSpeech](https://www.openslr.org/12) test-clean | As above | Test voices | CC BY 4.0 |
| [SLR83](https://www.openslr.org/83), British Isles dialects | Google (Isin Demirsahin, Oddur Kjartansson, Alexander Gutkin, Clara Rivera, 2020) | Test voices, and training of an earlier vocoder that was dropped. **None of the weights here were trained on it** | CC BY-SA 4.0 |
| [GNU binutils](https://www.gnu.org/software/binutils/) 2.43, GCC | The GNU project | Assembler and checks for the DSP, compiler for the ARM processor | GPL-3.0-or-later |
| [freedv-gui](https://github.com/freedv/freedv-gui), [codec2](https://github.com/drowe67/codec2) | David Rowe, Mooneer Salem and the FreeDV contributors | Comparison on a PC | LGPL-2.1 |
| [PyTorch](https://pytorch.org/) | The PyTorch contributors | Training (2.16) | BSD-3-Clause and others, as its package says |
| [DistillMOS](https://github.com/microsoft/Distill-MOS) 0.9.1, [speechmos](https://pypi.org/project/speechmos/) 0.0.1.1, [pesq](https://github.com/ludlows/python-pesq) 0.0.4 | Benjamin Stahl and Hannes Gamper (Microsoft); Microsoft; ludlows | Measuring speech quality | MIT, as their packages say |
| C6000 code generation tools, C674x handbook (SPRUFE8) | Texas Instruments | A second check of the DSP change | TI's own terms. Nothing of TI's is included or needed |
| [Claude Code](https://claude.com/claude-code) | Anthropic | Writing the additions in this fork: code, tests and texts | |

Steinar Aanesland (LA5VNA) directed the work and tried it on the radio.

Is something of yours missing here, or described wrongly? Open an issue, and it will be put right.
