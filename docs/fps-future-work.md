# FPS on the ToE adventure map: where it stands, what is left (brief, 2026-12-08)

The fps work on the tilted, zoomed-out adventure map was paused here at the user's request. This brief is the starting point for the next round. The full history, with every measurement, is in the last English sections of [performance-energy.md](performance-energy.md).

Rules the user set for this work: no `RECOMP_*` on/off switches for optimizations (they are the engine's behaviour, A/B-tested against a build without them), and never trade what is drawn for speed: no LOD, no skipped effects, no reduced-rate passes. Every change is checked with probe frames.

## Where it stands (main 18a37a6, the installed app; M2 Pro)

| View | fps | draws a frame | triangles a frame |
|---|---|---|---|
| Rise to Power, the user's save (`save_3.sav`): tilted far view over the forest | ~31 | 1570 | 3.0 M |
| The far tilted view measured on 2026-12-06 (save 0 of the older saves) | ~46.7 | 1995 | 906 k |
| A lighter far view (another of the older saves) | ~55 | 1555 | 669 k |

How it got here (2026-12-06 to 12-08), on the 906 k view unless noted: the larger vertex pool (3–9 → 32 fps), the draw-path fixes and the MaxVertexIndex correction (32 → 40), XMM registers and flags in C locals (`xmm_flag_cache`, +11% on the 669 k view), the pool one size class up (Rise to Power 14 → 28), index fills reported to the d3d9 layer and no prewrite hints (Rise to Power 28 → 29.6, this view 44 → 46), then four smaller steps (Rise to Power → 31, this view → 46.7).

## Where the time goes (Rise to Power, ~33 ms a frame)

The game thread is busy the whole frame. The d3d9 render thread is idle about 75% of the time and the other cores are almost unused, so more fps means less work on the game thread or work moved off it.

| Area | Share of the game thread | Notes |
|---|---|---|
| Reflection and shadow passes | ~40%, overlapping the rows below | `0057a5d0` (reflection, its scene walk `00547750`), `0057c1f0`, draw lists `0057ba00`/`0057e1d0`/`0057ec90` |
| Animation | ~25% | Granny sampling and poses (`0055a810`) and bounds skinning (`00554fb0`). Already native: `50011890`, `500127b0`, `50028950`, `50028b90`, `50010900`, the bounds positions. Still translated: the Granny orchestration (`5003cfc0`, `50016f40`, `5003ce40`, `5003c5b0`, ...) and the game's animation glue (`005529e0`, `00554ad0`, `00557730`) |
| d3d9 draw path | ~15–20% | page compares and copies (`gpu_sync_buffer_range_`), the index scans of the gaps native fills don't cover, upload copies into the command stream (`Batch::put`), `mprotect`, bookkeeping (`release_frees`, `map_clear`) |
| Particles | ~5% | `005a2510`, evaluated in both the main and the reflection pass |

## Options, by expected gain on the Rise to Power save

1. **The draw path's remaining work on the render thread (~10%, ~31 → 34 fps).** Move the page compares and copies, the gap scans and the upload copies (about 15% of the game thread) to the d3d9 render thread. The hard part is that each copy must capture the buffer as it was at the draw: the game may rewrite it right after. Appends under NOOVERWRITE are safe by contract; anything else needs the next Lock or write fault on those pages to wait for pending copies. This stays inside `kit/dx/d3d9.cpp`, helps every map, and the existing verifiers check it (`RECOMP_D3D9_SYNC_VERIFY=1`). Best value per effort.
2. **Animation on worker threads (~15–20%, ~31 → 37 fps).** Sample the visible objects' poses in parallel. Translated guest code cannot run off the guest thread (the runtime's cooperative scheduler baton, [kit/docs/architecture.md](../kit/docs/architecture.md)), so the whole per-object Granny sampling path must first be native. That includes the orchestration functions skipped so far (`5003cfc0`, `50016f40` and their callees), each exact and checked like the existing ports in `native/granny.c`. Several days of work, real risk.
3. **Share work between the main and reflection passes (uncertain).** The reflection repeats much of the scene walk with a mirrored camera. Sharing the culling or per-object preparation without changing the picture needs reverse engineering of the game's render code. Replaying the particle output already failed: every quad depends on its pass's camera (performance-energy.md, the 2026-12-06 section).
4. **Small single-thread items (1–3% each).** Uploads without the extra copy into the command stream. A native `005a2510` (1771 instructions, 52 calls; its camera-independent part could then be shared by both passes). The remaining sync and `mprotect` work on vertex-buffer pages.

Projection: 1 and 4 bring the Rise to Power save to the mid-30s. 50+ on a view this dense needs 1, 2 and 3 together.

## How to measure

The app runs from the shell with a scratch copy of the player's profile (`~/Library/Application Support/HommaRe-ToE`, copied whole), never the real one:

```
RECOMP_FPS_LOG=1 RECOMP_UNSEEN_FPS=0 RECOMP_ASSUME_FOCUS=1 RECOMP_LAUNCHER=0 RECOMP_HOST_NO_AUDIO=1
RECOMP_MAX_SECONDS=80 RECOMP_NATIVE_SCREENS=1 RECOMP_NATIVE_SCREENS_SCRIPT=<load script>
RECOMP_PROFILE_DIR=<scratch profile> <app>/Contents/MacOS/HommaRe-ToE
```

The load script (four lines):

```
main_menu 4000 {"do":"press","name":"single"}
main_menu 2000 {"do":"press","name":"load_game"}
load_game 3000 {"do":"select","index":0}
load_game 2000 {"do":"load"}
```

- **Rise to Power:** the profile copy holds only `save_3.sav`. No autoexec and no keys, so the save's own camera is used. Read the `d3d9 frame: N frames; per frame ... draws ... prims` lines after `script: load_game 2000` and skip the first ~15.
- **The far tilted views:** `profiles/autoexec_a2.cfg` holds `mission_camera_def_pos 50 -30 16 69`, and the run adds `RECOMP_AUTO_KEYS="74:click:0.238:0.842,77:Home"` and `RECOMP_MAX_SECONDS=100`. Read after `auto input at 77.0 s: Home` and skip three. Which save the load screen lists first depends on the saves' modification times: a copy with `ditto` keeps them (the 669 k view), a copy with `cp -R` resets them (the 906 k view). Check draws and triangles in the log to know which view you got.
- **A/B:** at least two runs of each build, interleaved, against a copy of the build without the change.
- **Profile:** `sample <pid> 12 1 -file out.txt` about 45 s into a Rise to Power run; look at the main thread only.
- **Picture:** add `RECOMP_D3D9_PROBE_HOTKEY=1 RECOMP_HOST_DUMP_DIR=<dir>` and an `F8` auto key, then compare `probe_interactive-001_178_1920x1200_rt.ppm` (main view), `..._200_512x512_rt.ppm` (reflection) and `..._192_1024x1024_rt.ppm` (shadow). Fire glows flicker, so judge a difference against a second run of the same build.
- **Diagnostics:** `RECOMP_D3D9_SYNC_STATS=1` (per-second sync line: bytes compared, re-closes, faults, draws spanned by index fills, indices scanned), `RECOMP_D3D9_SYNC_VERIFY=1`, `RECOMP_GRANNY_NATIVE=check`, `RECOMP_HOMM5_GPU_SKIN=check` or `gpucheck`.

Pitfalls met during this work:
- On battery, especially when it runs low, the Mac throttles and the numbers mean nothing (`pmset -g batt`).
- A `RECOMP_PROFILE_DIR` that does not exist makes the game create an empty profile, with no saves to load.
- The test window must get no input: a click or the cursor at its edge moves the camera. Draws and triangles in the log show it.
- Stop test runs by their scratch path, never by the app's name: the player may be running the installed game.
- The map can open in a vertex-pool eviction state (~5000 draws, 10 fps, tens of GB of buffer locks a frame). The current pool size holds the views above, but a denser map may need the next size class (`native/scene.c`, `HOMM5_POOL_VERTS_DEFAULT`). At 10 fps the scripted `Home` key can be lost.

## Known gaps

- The game-backed `kit/tools/recomp/tests/test_translate.py` has a stale `X86` struct (no `xmm` or `mxcsr`) and fails its layout check before running anything.
- The base game and Hammers of Fate were not measured. ToE-only so far: the pool size class, dropping the pool prewrite hook, and the native `50010900`. The index reports and the translator changes apply wherever the shared code and the game.toml options are used.
- `kit/tools/format.py` fails on files this work did not touch, and `native/` has no `.clang-format`: format changed lines only, in the style around them.
