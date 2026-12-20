# Roadmap

Milestones follow section 7 of the Mega Prompt. Each module file in `src/` already exists with its
entry point; its header says which phase fills it in.

## Phase 1 (done)
- xsdk toolchain setup script; Makefile + CMake build to `coldchromebox360.xex` (title ID `0x43435842`)
- `cc_endian.h` byte-order helpers; logging and PASS/FAIL self-checks to `game:\coldchromebox360.log`
- Fixed arenas and a lock-free block pool; SPSC rings
- Core 1 feeder thread at 48 kHz, 16-bit stereo master, preview voices, test tone, meters
- Unified `cc_pad_state_t` from XInput with deadzones, edges and D-pad auto-repeat
- 720p Xenos 2D renderer, dual Light/Dark theme with crossfade, Blades shell, Sequencer grid editor
- Host unit tests and a CI workflow

### Needs the first console run
- Confirm the log shows `checks: N passed, 0 failed` and no driver underruns.
- Confirm the screen matches `ui_concepts/01_SEQUENCER_BLADE.png` in layout and both themes.

## Phase 2
`clock.c` (960 PPQN inside the audio render loop, MPC3000 / SP-1200 / Dilla / Pushed swing),
`dsp_808.c`, `dsp_909.c`, `synth_poly_keys.c`, `synth_mono_bass.c`, `synth_lead_arp.c`, playback
of the 8x16 pattern with a live playhead.

## Phase 3
`theory.c`, Genre Profiles, Energy slider, `fx_vibe.c`, `history.c` 64-step Undo/Redo,
`quick_menu.c` (theme toggle moves here from RS).

## Phase 4
`file_browser.c`, `crate_digger.c`, `sampler.c` (WAV / XWB / Xbox ADPCM), Time Stretch & Chop Lab,
`visualizer.c`.

## Phase 5
`disc_ripper.c` on Core 2, extraction toast and progress card, `media_vault.c`, `movie_player.c`,
`metadata_scraper.c`.

## Phase 6
Song Chain Arranger, `project.c` (`.x360g` / `.x360gb`, Master + 8 stem WAV bounce),
`kb_mouse.c`, HID/GIP pad mappers, `midi_udp.c`, `community.c` (curl-xenon).
