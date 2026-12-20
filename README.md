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
| 1 | Toolchain, big-endian macros, logging, Core 1 48 kHz audio thread + SPSC rings, XInput, 720p dual-theme renderer | **Done** (booted on a console) |
| 2 | 960 PPQN swing clock, 808/909 DSP, Poly Keys, Acid/Sub Bass, Lead/Arp, 8x16 sequencer playback | **Done** (awaiting console test) |
| 3 | 64-bit theory seed engine, Genre Profiles, Energy, Vibe FX, 64-step Undo/Redo + Quick Menu | **Done** (awaiting console test) |
| 4 | Crate Digger scanner (.xex/GOD/.xbe/.xwb/ADPCM), Time Stretch & Chop Lab, File Browser | In progress |
| 5 | Core 2 disc ripper, extraction toast, Media Vault launcher, Trigger-Reverse movie sampler, scraper | UI done; back end next |
| 6 | Song Chain Arranger, .x360g/.x360gb, Master/Stem WAV bounce, KB/mouse + modern pads, PermaLAN MIDI, Community | Arranger playback and UI done; rest next |

Diagnostics and `PASS:` / `FAIL:` self-checks go to `game:\coldchromebox360.log`. The controls are
listed in the table further down.

## The Blades UI, rendered on a PC

`make preview` runs the real UI code on the host and rasterises exactly the triangles it would send
to Xenos, one frame per screen and theme, plus mid-animation frames, and writes side-by-side sheets
against the references (`build/preview/compare_*.png`). `make preview PREVIEW_ARGS=--docs` refreshes
the images below. The renders' file names don't all match their contents; the reference column names
the picture each screen is matched to.

| Screen | Reference | Vista Crystal Chrome (light) | Obsidian Chrome / Studio Night (dark) |
|---|---|---|---|
| 01 Sequencer | 01_SEQUENCER_BLADE.png | ![light](docs/preview/01_sequencer_light.png) | ![dark](docs/preview/01_sequencer_dark.png) |
| 02 Crate Digger | 02_CRATE_DIGGER_BLADE.png | ![light](docs/preview/02_crate_digger_light.png) | ![dark](docs/preview/02_crate_digger_dark.png) |
| 03 Song Player / Ripper | 03_SONG_PLAYER_RIPPER_BLADE.png | ![light](docs/preview/03_song_player_light.png) | ![dark](docs/preview/03_song_player_dark.png) |
| 04 Drum Synths | 04_DRUM_SYNTHS_BLADE.png | ![light](docs/preview/04_drum_synths_light.png) | ![dark](docs/preview/04_drum_synths_dark.png) |
| 05 Arranger | 05_ARRANGER_BLADE.png | ![light](docs/preview/05_arranger_light.png) | ![dark](docs/preview/05_arranger_dark.png) |
| Synth Rack (LS click on Drum Synths) | 08_QUICK_MENU_UNDO_REDO_v1.png | ![light](docs/preview/08_synth_rack_light.png) | ![dark](docs/preview/08_synth_rack_dark.png) |
| Community feed | 09_QUICK_MENU_UNDO_REDO_v2.png | ![light](docs/preview/09_community_light.png) | ![dark](docs/preview/09_community_dark.png) |
| Producer hub (LS click on Community) | 06_SYNTH_RACK_BLADE_v1.png | ![light](docs/preview/06_community_hub_light.png) | ![dark](docs/preview/06_community_hub_dark.png) |
| Quick Menu (Back) + extraction toast | 10 (light) / 11 (dark) | ![light](docs/preview/11_quick_menu_light.png) | ![dark](docs/preview/11_quick_menu_dark.png) |
| Media Vault (Start) | 12_MEDIA_VAULT_LAUNCHER_BLADE.png | ![light](docs/preview/12_media_vault_light.png) | ![dark](docs/preview/12_media_vault_dark.png) |
| Motion: RB slide, mid-way | video_refs/01 | ![light](docs/preview/motion_rb_slide_light.png) | ![dark](docs/preview/motion_rb_slide_dark.png) |
| Motion: LB chrome sweep, mid-way | video_refs/01 | ![light](docs/preview/motion_lb_sweep_light.png) | ![dark](docs/preview/motion_lb_sweep_dark.png) |
| Motion: Quick Menu pop-out | video_refs/02 | ![light](docs/preview/motion_qm_pop_light.png) | ![dark](docs/preview/motion_qm_pop_dark.png) |
| Motion: Media Vault door swing | video_refs/03 | ![light](docs/preview/motion_vault_swing_light.png) | ![dark](docs/preview/motion_vault_swing_dark.png) |

### Controls

| Input | Action |
|---|---|
| LB / RB | Previous / next blade (RB slides, LB sweeps); in the Media Vault, previous / next category |
| LS click | Sub-view: Drum Synths <-> Synth Rack, Community feed <-> Producer hub |
| RS click | Play / Pause (on the Arranger: plays the song chain from the selected block) |
| B | Stop if playing, otherwise back to the Sequencer; closes overlays |
| Back (Select) | Quick Menu: Undo, Redo, Copy / Paste Pattern, Quick Save (.x360g), Reset Track, Panic, Toggle Theme |
| Start | Media Vault launcher |
| Hold Back + Start | Exit |
| D-pad, A | Move, toggle a step (Sequencer) / select (other blades and menus) |
| Hold A + left stick | Edit the step's velocity (up / down) and pitch (left / right) |
| X / Y (Sequencer) | Reroll the theory seed / open the Crate Digger |
| LT / RT (Sequencer) | Live mute of the cursor track / fill; both together stutter |
| Sticks (Sequencer) | Macros: filter cutoff + resonance (left), delay mix + sidechain pump (right) |

Each blade's footer shows its own A / X / Y / trigger jobs, as in the references.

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
