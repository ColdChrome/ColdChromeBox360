# ColdChromeBox360 architecture

## Team ownership (Mega Prompt, section 0)

Each module has one owning role. Cross-role calls go only through the headers listed here.

| Role | Owns | Contract headers |
|---|---|---|
| `sys_arch` | Makefile/CMake, `src/core/*`, `src/main.c`, thread placement, pools, logging | `cc_endian.h`, `cc_pool.h`, `cc_spsc.h`, `cc_thread.h`, `cc_log.h` |
| `dsp_audio` | `src/audio/*` | `audio_thread.h` (command and meter rings, engine render) |
| `seq_theory` | `src/sequencer/*` | `pattern.h` (Phase 1), `clock.h`, `theory.h`, `history.h` |
| `storage_crate` | `src/storage/*`, `sampler.c` decoding | `project.h`, `crate_digger.h`, `disc_ripper.h` |
| `ui_blades` | `src/ui/*` | `renderer.h`, `theme.h`, `blades.h`, `easing.h` |
| `io_net` | `src/input/*`, `src/net/*` | `controllers.h` (`cc_pad_state_t`), `midi_udp.h` |

## Threads

| Core / HW thread | Thread | Priority | Work |
|---|---|---|---|
| Core 0 / 0 | main | 0 | input poll, UI state, animation, Xenos command recording, present |
| Core 0 / 1 | (idle on purpose) | | leaves Core 0's issue slots to the UI thread |
| Core 1 / 2 | audio feeder | +4 requested | waits on `xsdk_audio_next_frame`, renders 256 samples, queues |
| Core 1 / 3 | logflush | -3 | drains the lock-free log ring to `game:\coldchromebox360.log` every 25 ms (kept light: DSP sibling) |
| Core 2 / 4 | storage, ripper | -3 | scans, bank parsing, decodes, project/bounce I/O; disc rips. Shares the thread with the kernel's audio callback |
| Core 2 / 5 | stream | 0 | decodes streamed songs (local or LAN) ahead into the engine's stream ring |
| Core 2 / 5 | peernet, peerfetch | -3 | LAN beacon, HTTP Range server, library fetches, network bring-up retries; stream read-ahead and Save-to-Local |

The kernel's own audio callback runs briefly on hardware thread 4 every 5.33 ms (xsdk
docs/GUIDE.md, "Audio"), which is why the hw 4 workers run below normal priority. Every thread off
hw 0/2 blocks on an event, condition variable or `poll()` when idle. `src/core/cc_thread.h` is the
source of truth (`CC_HW_THREAD_*`, `CC_PRIORITY_*`).

Blocking LAN I/O (the `peerN:` drive) is allowed only on threads that set the per-thread may-block
flag (`cc_thread_set_may_block`): the workers and the peer threads do, the UI and DSP threads never.

Logging (`cc_log`, `cc_check`) never blocks the caller once `cc_storage_init` has started the ring
(`cc_log_start`): lines are formatted into a fixed 256-line lock-free ring and written by
"logflush"; a full ring drops lines and the flusher reports how many. `cc_storage_shutdown` stops
the ring and flushes synchronously.

## Real-time audio rules

Everything reachable from the feeder loop (`audio_thread.c`) must not allocate, lock, log or do
I/O, and every loop is bounded by the block size, the voice count or a ring capacity. Communication
is two lock-free SPSC rings (`cc_spsc.h`): UI to audio commands (1024 entries) and audio to UI
meter frames (64 entries). `tests/host/test_main.c` renders 20,000 blocks with commands
interleaved while `malloc`, `calloc`, `realloc` and `free` are trapped with `--wrap`, and fails if
any are called.

The engine mixes in float and quantises the master to 16-bit stereo, the spec's output format and
the same quantiser the Phase 6 offline bounce will use, so live playback and exported WAVs match
sample for sample. The feeder expands that into xsdk's 6-channel planar float frame (front L/R
carry the mix; the other four channels are zeroed every frame because slots are reused).

## Byte order

Xenon is big-endian. Never cast file or packet bytes to structs of multi-byte fields. Read and
write them with `cc_rd_le32`, `cc_rd_be16`, `cc_wr_le16`, etc. from `cc_endian.h`, naming the
format's byte order. The helpers use `__builtin_bswap16/32/64` only when the host differs, are safe
on unaligned pointers, and are tested on the little-endian host and self-checked on the console at
start-up.

| Data | Order |
|---|---|
| RIFF WAV, XWB, Xbox ADPCM, PC network packets, exported stems | little-endian |
| `.x360g` / `.x360gb` (magic `X36G`, version, CRC32) | big-endian |
| STFS / SVOD / GDF structures | per format; always via the helpers |
| xsdk audio frames, vertex data for the GPU | host order (big-endian), as xsdk documents |

## Memory

`cc_pool.c` sets up four arenas at start-up: core (8 MB) and audio (4 MB) as static .bss, plus
sample (96 MB) and worker (16 MB) reserved once from the heap so the `.xex` image stays small. After
start-up nothing is freed or re-allocated. `cc_block_pool_t` gives a lock-free fixed-block free
list for buffers handed between threads. GPU memory is separate: the renderer makes one
`xsdk_gpu_alloc` for a triple-buffered vertex ring and fences each region before reuse.

## Rendering

`renderer.c` tessellates all shapes (gradient rects, rounded rects, circles, arcs, glass panels,
LED cells, controller glyphs) on the CPU into a 16,383-vertex (512 KiB) staging batch that stays in
Xenon's L2, copies each full batch with xsdk's `memcpy` (in-order stores, safe in write-combined
memory, ~10x a volatile word loop) into a triple-buffered vertex ring, invalidates it, and draws one
triangle list per flush with source-alpha blending. A flush is one `xsdk_gpu_draw`, whose count is a
16-bit field, so the batch bound also keeps every draw under 65,535 vertices. Widgets drawn many
times a frame with one look (the Sequencer's step pads and knob bodies) are recorded once
(`cc_r_record_begin`) and replayed translated (`cc_r_replay`): identical triangles at a fraction of
the CPU cost. `make perf` times the heaviest screens and transitions on the host with a Xenon
estimate; the main loop logs frame CPU time, missed vblanks and DSP load every 10 s. Text is baked
Roboto glyphs in the same atlas, so it batches with the shapes (xsdk's 10x20 bitmap font stays
open as a fallback). A layer transform (projective matrix plus opacity) drives blade slides, the
Quick Menu pop-out and the Media Vault door swing.

## Themes and motion

`theme.c` holds two palettes with identical geometry and interpolates every colour between them.
`cc_theme_toggle` reverses smoothly even mid-fade. Blades and the theme fade use
`cc_ease_out(t) = t * (2 - t)` as the spec writes it; `cc_ease_out_cubic` (true cubic-out) is
available for the harder-landing Quick Menu and toasts seen in the reference videos.
