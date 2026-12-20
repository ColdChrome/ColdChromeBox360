# ColdChromeBox360

A native Xbox 360 `.xex` homebrew groovebox, sampler and physical-media vault for RGH/JTAG consoles,
built on the open-source [xenosworks/xsdk](https://github.com/xenosworks/xsdk) toolchain
(`powerpc-xsdk-elf`, GCC 15.3, `elf2xex.py`). No Microsoft XDK material is used.

The master specification is [docs/ColdChromeBox360_MegaPrompt.txt](docs/ColdChromeBox360_MegaPrompt.txt).
Visual targets are in [`ui_concepts/`](ui_concepts) (12 reference renders) and motion targets in
[`video_refs/`](video_refs) (3 animation references plus extracted keyframes in `video_refs/frames/`).

![Sequencer blade concept](ui_concepts/01_SEQUENCER_BLADE.png)

## Status: Phase 1

| Phase | Scope | State |
|---|---|---|
| 1 | Toolchain, big-endian macros, logging, Core 1 48 kHz audio thread + SPSC rings, XInput, 720p dual-theme renderer | **Done** (builds; awaiting first console run) |
| 2 | 960 PPQN swing clock, 808/909 DSP, Poly Keys, Acid/Sub Bass, Lead/Arp, 8x16 sequencer playback | Next |
| 3 | 64-bit theory seed engine, Genre Profiles, Energy, Vibe FX, 64-step Undo/Redo + Quick Menu | |
| 4 | Crate Digger scanner (.xex/GOD/.xbe/.xwb/ADPCM), Time Stretch & Chop Lab, File Browser | |
| 5 | Core 2 disc ripper, extraction toast, Media Vault launcher, Trigger-Reverse movie sampler, scraper | |
| 6 | Song Chain Arranger, .x360g/.x360gb, Master/Stem WAV bounce, KB/mouse + modern pads, PermaLAN MIDI, Community | |

What Phase 1 does on the console:

- Boots with the xsdk logo, opens Xenos at 1280x720, paced to vblank (60 FPS).
- Draws the Blades shell: curved colour blade tabs, chrome header with live stereo VU, Vista glass
  content panel, controller legend; **LB / RB** slide between the six blades with the spec's
  `t * (2 - t)` ease.
- **Light "Vista Crystal Chrome"** and **Dark "Obsidian Chrome / Studio Night"** themes,
  crossfaded live with **RS (right stick click)** (moves to the Quick Menu in Phase 3).
- Sequencer blade: 8 tracks x 16 steps with the demo French House pattern. **D-pad** moves,
  **A** toggles a step and auditions it, **X** auditions the column, **B** is Panic.
- Core 1 audio: a feeder thread on hardware thread 2 renders 256-sample blocks at 48 kHz,
  quantised to 16-bit stereo, into xsdk's audio driver. **Hold LT** for a 440 Hz test tone.
- **Back + Start** exits. Diagnostics and `PASS:` / `FAIL:` self-checks go to
  `game:\coldchromebox360.log`.

## Phase 1 UI, rendered on a PC

`make preview` runs the real UI code on the host and rasterises what it would send to Xenos
(flat-shaded approximation; the console interpolates gradients smoothly):

| Vista Crystal Chrome (light) | Obsidian Chrome / Studio Night (dark) |
|---|---|
| ![light](docs/preview/sequencer_light.png) | ![dark](docs/preview/sequencer_dark.png) |

## Building

On Debian/Ubuntu or WSL:

```sh
scripts/setup_toolchain.sh          # packages, xsdk checkout, GCC 15.3 cross toolchain, libxsdk.a
make                                # -> build/xbox/coldchromebox360.xex
make test                           # host unit tests, no toolchain needed
make preview                        # PNG previews of every blade in both themes (numpy + Pillow)
```

`make` takes `XSDK=<xsdk checkout>` (default `~/xsdk`) and `XSDK_TOOLCHAIN=<prefix>` (default
`~/xsdk-gcc`). Copy `build/xbox/coldchromebox360.xex` to the console (e.g. `Hdd1:\Apps\ColdChromeBox360\`)
over FTP, launch it from the dashboard, and send back `coldchromebox360.log` from the same folder.
Xenia Canary works for crash/smoke checks only: it has no display controller, so
`xsdk_present_open` fails there (xsdk docs/GETTING_STARTED.md).

## Repository layout

```
Makefile, CMakeLists.txt     build entry points (Makefile drives CMake with xsdk's toolchain file)
src/main.c                   start-up, self-checks, 60 FPS main loop (Core 0)
src/core/                    cc_endian.h (byte order), cc_log, cc_pool (fixed arenas), cc_spsc.h, cc_thread
src/audio/                   audio_thread.c (Core 1 feeder + engine); synth/DSP modules (Phase 2-4)
src/sequencer/               pattern.c (data model); clock, theory, history (Phase 2-3)
src/storage/                 crate digger, ripper, movie player, project files (Phase 4-6)
src/ui/                      renderer.c, theme.c, blades.c, easing.h, shaders/; menus and vault (Phase 3-5)
src/input/                   controllers.c (unified cc_pad_state_t); kb_mouse.c (Phase 6)
src/net/                     community, metadata scraper, PermaLAN MIDI (Phase 5-6)
tests/host/                  native unit tests, including the zero-allocation audio proof
docs/                        ARCHITECTURE.md, ROADMAP.md, the Mega Prompt spec
ui_concepts/, video_refs/    visual and motion references
```

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for threads, memory, byte-order rules and module
ownership.

Xbox and Xbox 360 are trademarks of Microsoft. This project is not affiliated with or endorsed by
Microsoft.
