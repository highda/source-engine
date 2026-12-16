# Improvement entry points (HL2 Vita port)

Untracked working ledger. Measurements from real hardware (PS Vita, SD2Vita ux0) and Vita3K, 2026-10-26.
Decision: the port keeps Source's real shaders (no fixed-function rendering).

## Measured on hardware

Build: `vita-dev` (event-flag CThreadEvent), `-vitadebug`, 640x368. Logs: `ux0:data/hl2_vita_boot*.txt`, `ux0:data/halflife2/engine*.log`.

| What | Value |
|---|---|
| Steady state | 46-49 fps average over gameplay periods, 25-75 fps per 10 s period |
| Frame cost | host 19.5-20.5 ms, render 14.4-15.2 ms, server 5.2-5.7 ms, main thread waits 2.6 ms |
| Thread load | engine thread 77-94% busy (core 0), render thread 67-75% (core 2), worker 0 (server) 9-40% (core 1), worker 1 2-3% |
| Per-draw cost | quiet scene: 42 draws/frame, yet ~17 ms render on both engine and render thread, about 0.4 ms per draw |
| First-run shader compiles | 73 compiles, 50 s total, 0.3-2 s each, on the render thread (picture and audio freeze) |
| Warm cache | 77 compiles in 0.4 s total |
| Load d1_trainstation_01 | ~26 s with warm cache; first run 84 s (540 MB in ~31,000 reads) |
| Load d1_trainstation_02 | ~30 s: ~9 s file reads (~20 KB average read, ~5.5 MB/s), ~3.5 s lightmap + static prop lighting, ~2.5 s texture uploads, rest CPU |
| Memory | ~44 MB free after all game modules, ~23-31 MB low point in game |
| Server spikes | `npc_template_maker` thinks 20-27 ms each in d1_trainstation_02, ticks up to 78 ms |

A/B (2026-10-26): vitaGL shader code in VRAM + cached memory pools (`HL2_VITA_VGL_MEM=1`, app SRCV00091) vs regular: 46.3 vs 48.8 fps, identical long frames. No gain; not adopted.

## Entry points, ranked

### 1. Shader cache generated in Vita3K (stutter)
- Verified: all 59 cache files present on both sides are byte-identical (`ux0:data/shader_cache/SRCV00001/v2/{v,f}/<xx>/<hash>.gxp`). Vita3K runs the user's own `libshacccg.suprx`.
- Plan: run maps unattended in Vita3K (`+map <name>` in `commandline.txt`), collect the cache, merge it into the card's cache (additive, files keyed by source hash).
- Limit: only shaders drawn from where the game runs get compiled; no input in Vita3K yet, and in-game rendering is black there (draws still happen, so compiles still happen).
- Tools: `VITA3K_AUTO_SCREENSHOT`, `SIGUSR1` thread dump, runner scripts in the session scratchpad.
- Master cache: `~/code-projects/vita-shader-cache/SRCV00001` (68 files on 2026-10-26: hardware and Vita3K merged).
- Full coverage (user priority). A blind precompile of every combo is not practical: 366 `.vcs` files hold ~707,000 static x dynamic combos (`lightmappedgeneric_ps20b` 2,187 x 96 = 210k, `skin_ps20b` 98k, ...); the Vita uses the vs20/ps20b family, still hundreds of thousands. Point Insertion needed 73. Script: `vcs_scope.py` (session scratchpad).
- Implemented (user decision: precompile at map load is the way): per-map shader pair lists. The pairs a map draws are recorded in `hl2/cfg/vita_shaders/<map>.cfg` (glshaders.cfg format) and created + linked during the map's next load, before the material precache (`vita_shaders_map`, `vita_shaders_save` in `materialsystem/shaderapidx9/vertexshaderdx8.cpp`; engine call in `engine/client.cpp` FinishSignonState_New; ToGL `GLMShaderPairInfo::m_lastMark` tells which pairs were drawn since the map's load). Saved at the next map load and at shutdown only (not periodically: the render thread selects pairs while a level runs). Log: load marks "shader preload start/done" with compiles and time; engine.log "vita_shaders: <map>: N pairs recorded, M new" and "Loaded program cache file ... total successfully linked". Optimizing the preload itself comes later.
- Verified in Vita3K (commit cc3ec836): fresh launch into d1_trainstation_01 with a recorded list preloaded 39 shaders during the load; 1 more at first draw in the first 30 s of play (39 before). Shader cache keys unchanged (label written as "label:none" in the GLSL vitaGL hashes).
- Vita3K warm-up done 2026-10-26: 69/70 maps, master cache 101 shaders. `d2_coast_02` never started loading from `+map` (stayed at the menu, twice); cause unknown.
- Next for coverage: generate lists in Vita3K with `r_novis 1`, camera sweeps and teleports; merge hardware-learned lists; option to ship lists (portable text). Eager fallback for maps without a list: measure on a warm cache first.

### Draw state measured in Vita3K (counts are platform-independent)
d1_trainstation_01, per frame: 16-46 draws, 15-22 shader pair switches (about half the draws), 56-83 glUniform4fv calls with 1,720-2,363 vec4 (0.6-1.8 KB per draw), 0 glBufferSubData. ToGL re-uploads the whole used constant range of a program after every switch (GL uniforms are per program); vitaGL keeps each program's values, so re-uploads of unchanged values are redundant and mark the program's uniforms dirty (whole uniform buffer copied at the next draw). Candidate fix: per-pair copy of the last uploaded constants, upload only changed slots. Needs hardware timing first.
- Further option (not done): material-driven precompile. At each map's material precache (`materials->CacheUsedMaterials()`, `engine/client.cpp` FinishSignonState_New) the static combo of every material on the map is known; compile all dynamic combos (6-96) of exactly those through ToGL + vitaGL into the cache, in Vita3K. Still to check: whether the generated GLSL (so the cache hash) depends on runtime state (pairing, samplers, sRGB) beyond the combo.

### 2. Per-draw cost in the GL layer (steady-state fps)
- ToGL already uploads only dirty constant ranges (`togles/linuxwin/glmgr_flush.inl`), so the cost is deeper, likely vitaGL's draw path.
- vitaGL is built by `build-hl2.sh` without any speedhack and with error checking on (`NO_DEBUG` unset, 191 error-check blocks).
- Cheap test: A/B a vitaGL built with `DRAW_SPEEDHACK=1 SAMPLERS_SPEEDHACK=1 NO_DEBUG=1` (README: "may cause crashes/glitches"), via `VITAGL_DIR` and the side-by-side app mechanism in `launcher_vita/build.sh`.
- Then measure: do static meshes (world, static props) stay in GL buffer objects, and how many state changes per draw (shader pair switches, texture binds)?
- Measurement in place (commit fb58a03b, `-vitadebug`): "draw state per frame" line (program switches, texture binds, uniform uploads + vec4s, buffer uploads + KB) and an in-game frame-time histogram.
- A/B build ready: `hl2_vita_test2.vpk`, app SRCV00092 "Half-Life 2 SPD": vitaGL with `DRAW_SPEEDHACK=1 SAMPLERS_SPEEDHACK=1 NO_DEBUG=1` (built in the session scratchpad `vitagl-speed`), via `VITAGL_DIR=... HL2_VITA_TEST=2:SPD sh launcher_vita/build.sh`.
- Code reading (vitaGL `_glDrawElements_CustomShadersIMPL`): ToGL uses real VBOs on the Vita (pseudo buffers only for vendor "ARM") and `glDrawRangeElements` (top index known, no index scan). But a draw with any attribute not in a VBO (vitaGL's constant attributes, stride 0) is "not full VBO": vitaGL then copies vertex data per draw into temp GPU memory (`gpu_alloc_mapped_temp` + memcpy of top_idx * stride). Hypothesis to profile: how many draws take that path.

### 3. Load time: many small reads
- The port already has a directory-listing cache, 32 KB read-ahead and positional reads (`filesystem/filesystem_stdio.cpp`, `CVitaReadOnlyFile`), 64 KB write buffers.
- Remaining cost is the access pattern: materials and textures read entry by entry from VPKs at ~4 ms latency per read.
- Idea: prefetch or coalesce a level's VPK entries in larger sequential reads (order by archive offset), possibly on a worker during the load.
- Check how much of a load is AI node graph work.

### 4. Server-side AI cost
- `npc_template_maker` spawn thinks 20-27 ms (d1_trainstation_02 crowds). Look at re-parsing of the template's entity data per spawn (`CTemplateNPCMaker`, `Templates_*`, `MapEntity_ParseEntity`); cache the parsed result.
- The server frame already runs as a job on worker 0 (core 1, `engine/host.cpp`, `vstdlib/jobthread.cpp`). A fork-join of a worker-safe slice of AI is a further option.

### 5. Smaller items
- Water reflection every other frame.
- Log labels: the end of a map load (`SIGNONSTATE_FULL`, lightmap rebuild) is logged as an "in-game frame" (e.g. 10 s), which reads like a freeze. Relabel.
- Frame-time histogram per period in `-vitadebug` logs (e.g. buckets 33/50/100 ms), so sub-100 ms stutter shows up in A/B tests.

### 6. Threading overhead left alone (2026-10-29)
Found while fixing the polling waits (train scene profile with vdb 0.7.7, d1_trainstation_01 in the car). None is a busy wait; each was small enough, or risky enough, to leave for later. Percentages are shares of all samples or of the named thread's samples.
- **Thread-local lookups, ~2.5% of all samples, on every busy thread.** `pte_osTlsGetValue` (pthread-embedded's `pthread_getspecific`), from `CThreadLocal` users: `CDataCacheSection::BeginFrameLocking` / `Get` / `EndFrameLocking` (datacache), `CMaterialSystem::GetRenderCallQueue` and `m_pRenderContext.Get()` (materialsystem). Fix options: compiler TLS (`__thread`) on the Vita, which needs TLS relocation support in `so_loader`; or cache the value per call site where the thread is known (the render thread's context). Risk: the loader change.
- **CThreadFastMutex spinning under contention, ~1% of the engine thread.** `CThreadFastMutex::Lock` spins on `ThreadPause` (a CPU hint, a 50 µs sleep every 256th call on the Vita) and then sleeps; seen as `sceKernelDelayThread` samples called from it. Which mutex is contended is not identified yet (the stack frames stop in tier0). Fix options: find the lock (log the lock's address and caller on long spins), or a blocking fallback after a short spin.
- **A kernel event flag created and destroyed per job, ~1% of the engine thread.** Every `CJob` owns a `CThreadEvent` (`m_CompleteEvent`), and on the Vita that is `sceKernelCreateEventFlag` / `sceKernelDeleteEventFlag` per job; visible as `CThreadEvent::CThreadEvent` and `~CThreadSyncObject` samples, mostly from `CParallelProcessor` (parallel bone setup) queuing jobs. Fix options: a free list of event flags reused across jobs, or create the flag lazily only when someone waits on the job.
- Context: after the two fixes below, the render thread is the frame limit (97-98% busy), so these engine-thread savings would show as headroom more than fps until the render side gets cheaper.
- Measurement method that worked: launch with `+map d1_trainstation_01`, wait 175 s, hold the stick 2.5 s, read 11 periods of `swap ... fps` and `threads: cpu ms/frame` lines, alternate packages. Keep the screen on during runs (`vdb.py awake screen`): a game launched while the screen is dark is paused by the system at the map load. Compare runs only when `draw state per frame` (program switches, uniform uploads) matches: the passengers' path varies, one run drew 97/489 instead of 86/417.

### Ruled out / done
- Heap checks (100-120 ms) run only with `-vitadebug`.
- Clocks: already 444/222/222/166 MHz (`launcher_vita/main.cpp`), same as fgsfds's port.
- vitaGL VRAM-for-USSE + cached pools: no gain (A/B above).
- Lightmap rebuild already under the loading screen (`vita_lightmaps_at_load`, `engine/client.cpp`).
- Startup hang (40-50% of Vita3K launches; likely issue #5 on hardware): fixed, CThreadEvent on kernel event flags (`tier0/threadtools.cpp`, commit 93e0126e on `vita-dev`).
- Polling waits (2026-10-29): job threads and `CThreadSyncObject::WaitForMultiple` block on a wake flag that the events raise (`VitaAddListener`), instead of 1 ms polling rounds and `ThreadPause` spins. +1 fps in every period, engine thread 92-94% -> 84-89% busy. Commit e235294d on `vita-dev`.
- `CThreadRWLock::LockForWrite` reset its read event (a kernel call) on every write lock, 3% of the render thread; now only when it is set. +0.6-1.6 fps, render thread ~1 ms a frame faster. Commit 061a5111 on `vita-dev`.

## The other ports

### LargeVegetable (upstream) after our fork point
- Reddit release post 2026-10-21 (r/vitahacks 1xbc7ee, author Vegetable-Body-9659): "typically 25-45 FPS", 500 MHz overclock recommended, targets the original Xbox release's look, dynamic lighting mostly off, AI tools used heavily, next target Portal.
- v0.1.2-beta (2026-10-26) = one squashed commit `9a79a51a` on `upstream/vita` on top of our merge base 06ad2736, 27 files, +1,624. Main item: PREPARE SHADERS in the main menu, material-driven: every material under materials/ precached in batches, every dynamic combo of their shaders created into vitaGL's cache, then freed; resumable, ~20 min first run (`common/vita/vita_prepare_shaders.h`, `materialsystem/cmaterialsystem.cpp`, `materialsystem/shaderapidx9/vertexshaderdx8.cpp`, `gameui/VitaMenu.cpp`). Heap grew 15 MB during a full run (11.7 MB vitaGL's). Also: `dx9asmtogl2.cpp` shader text change (0.1.0 caches invalid), fix for a damaged cache file when quitting during a save, physics crash fixes (Route Kanal, Water Hazard: `vphysics/physics_object.cpp`, `game/server/physics.cpp`, ivp submodule), FOV/look acceleration/vehicle buttons, so_loader +338.
- Overlaps ours in `vertexshaderdx8.cpp`, `engine/host.cpp`, `launcher_vita/{main,so_loader}.cpp`, `build.sh`: merge needed before further shader work. Their precompile is the "material-driven precompile" option above, done for all materials; our per-map lists complement it (no 20 min step, cover only what a map draws). Their known issue #5 (hang at map load) is what our event-flag fix (93e0126e) targets.

### fgsfds (2023)
- `fgsfdsfgs/source-engine` branch `psvita`, one commit 60f74729 "psvita: make it start" (fetched locally as remote `fgsfds`).
- Uses fgsfds's vita-rtld loader (no license) and `togles/linuxwin/dx9asmtocg.cpp` (~4,000 lines, D3D9 shader asm to Cg directly, skipping vitaGL's GLSL path). Possible shader compile speedup; large, unfinished. Same clocks as ours; vitaGL VRAM/cached pools (tested above, no gain).
- Credit fgsfds (and keep author on cherry-picks) if anything is taken.

### Others
- No other public Source-on-Vita code on GitHub (368 nillerusr forks screened by name; fgsfds/LargeVegetable fork trees enumerated; correction 2026-12-16: isaacgravenor/source-vita (2023, nillerusr-based) exists, contents unchecked). Empty name-only repos: NookNationPlays/SOURCENGINEVITA, MetalGearFridge/srceng-vita.
- Yannis100/vita-port-skill (MIT): agent-skill docs that call LargeVegetable's port the open reference; its claims are unsourced.

## Open problems
- Vita3K: in-game frame renders black (menu and 2D fine; vitaGL 3D samples fine; resolution not the cause; even `mat_wireframe 1` black). Next: log render targets and display buffers in game vs menu.
- Hardware test 2026-10-27 results (logs in `~/code-projects/vita-logs/2026-10-27-test2/`; boot.3 = regular run 1, boot.2 = regular run 2, boot.1 = LOW 480x272):
  - Preload works: run 2 compiled 63 shaders in 0.7 s during the d1_trainstation_01 load and 4 in 0.1 s for d1_trainstation_02; 0 compiles in play in run 2 and LOW (run 1: 63 in play, 1.5 s total, warm cache).
  - In-game fps: run 1 42.6, run 2 47.4, LOW 50.3. Frames <=17 ms: 44% / 51% / 54%. LOW has 46% fewer pixels for ~6% more fps: CPU-bound, not GPU-bound.
  - Threads: engine thread 88-95% busy (core 0), render thread 68-89% (core 2), server worker 20-39%. GL calls measured: "gl draw vitaGL" ~67 ms/s + "gl flush states" ~34 ms/s, about 2 ms of a 15-19 ms render-thread frame: the remaining render-thread time is outside the GL draw path (not yet profiled). Engine side: "cl opaque renderables" up to 255 ms/s, "cl renderablelists" 67-82 ms/s.
  - Stutter before the plaza, all 3 runs: `Late precache of models/kleiner.mdl` then a 332-335 ms server tick ("other" 328 ms: the model load) in d1_trainstation_01 (security room scene). Fix idea: per-map late-precache list (models, sounds) recorded in play and precached at the next load, same mechanism as the shader lists.
  - Second spike, all 3 runs: `npc_breen` think 120-390 ms at tick ~409 right after d1_trainstation_02 starts (Breencast screens, likely scene/VCD or sound load).
- Hardware test 2026-10-27 (user's notes): regular run 1 and run 2 both had a stutter before the plaza, the rest of run 2 felt smooth; LOW (480x272) has short stutters while G-Man speaks in the intro. Mask flicker reproduces every time. Captions and credits are tiny, basically unreadable at 640x368 (check `cc_` caption font scaling and the credits font for the Vita's resolution).
- Flicker on Barney's Civil Protection mask as he takes it off in the security room, before the video call with Dr. Kleiner (d1_trainstation scenes). Seen in the regular app on 2026-10-26, not noticed in the VGL variant; the user thinks it was likely there before today's builds too, just unnoticed. Probably an existing rendering issue on that animated prop. Reproduce from a save just before the scene in both apps.
- Upstream candidates kept local: Vita3K branch `kubridge-commit-accounting` (kubridge accounting, GXM base vertex, Metal vertex layouts, upload guard, screenshot path, tools), vitaGL `hl2-vita-dev` (title ID terminator), pthread-embedded `sem-post-only-for-waiters`.

## Root map (2026-10-27): symptoms traced to their causes
- Stutter before the plaza (Kleiner): root = Valve precache bug. npc_kleiner/breen/eli/vortigaunt choose their default model in Spawn, so a point_template's copy precaches an empty name at map load. Fixed at the root in 5f164d6b (Precache sets the default). Verify on hardware: no "Late precache of models/kleiner.mdl", no 335 ms tick.
- Stutters during speech (G-Man intro in LOW, Breencast at the plaza): frames of 500-700 ms with no shader compiles and no file opens, but 8-16 reads taking 518-787 ms (50-90 ms per read) from already-open files (VPK archives). Suspect: voice WAVs loaded synchronously (`snd_async_minsize` 256 KB; smaller files and non-cached parts load blocking, `engine/audio/snd_wave_source.cpp`), plus raw SD throughput (~5.8 MB/s overall). Next: log every read over 20 ms with file, size, offset and thread; a raw SD read benchmark in -vitadebug (block sizes 16 KB to 1 MB) to know the device floor.
- Render-thread cost: 15-19 ms/frame for 40-80 draws = ~170-200 us per draw, of which the GL layer is ~27 us (flush 9, vitaGL draw 18). The rest is material system / shaderapi / stdshader per-draw CPU on the render thread (queued mode). Next: sections around shader Draw, CommitStateChanges, mesh lock/copy, lighting state setup.
- Tiny captions and credits: root = render target size. Proportional fonts scale with the 368 px height (12 px caption font ~9 px), are rasterized into 640x368 and stretched to 960x544. Same root as "half res". Upstream's note: 960x544 was tried and the GPU became the limit (6-15 ms swap waits); re-measured with test 3.
- Compiler flags checked: -O2 -ffast-math, hard float, NEON, -fPIC with hidden visibility. Not a root.

## Commits since the root map (vita-dev, 2026-10-27)
- 5f164d6b: templated NPC default-model precache (Kleiner stutter root).
- 41227ee1: profiling split: "sa commit state / sa material draw / sa render pass" (render thread per draw), "gl buffer lock/unlock", "en begin frame / en snapshot swap / en end frame", "ms async complete / ms begin queue" (engine thread), "[vita] slow read" lines (file, KB, offset, thread), "[vita] card read" benchmark at launch.
- c2eb5394: IO thread pinned to core 1, priority one step above the engine threads (was on core 0 behind the 90%-busy engine thread; ThreadSetPriority is a no-op on POSIX). Expect: "io" in the threads line; fewer or shorter slow reads on the engine thread during speech.
- Test 4 staged (ux0:downloads/hl2-test4, commandline -w 960 -h 544): checks the Kleiner fix (no "Late precache of models/kleiner.mdl", no 335 ms tick), full-res GPU-boundness (swap time, render thread vs frame), the render-thread split, the slow-read causes, the card's raw throughput.

## Test 4 results (2026-10-27, 960x544, build c2eb5394; logs `vita-logs/2026-10-27-test4/`)
- Card floor: sequential 12.2 MB/s (32 KB blocks) to 15.6 MB/s (256 KB+); random 32 KB read 2.9 ms. So a 740 KB read is ~60 ms whatever we do; the lever is fewer and earlier reads.
- Full-res: 33.0 fps, host frame 30.3 ms, main waits for the render thread 9.0 ms/frame, swap 9.3 ms per frame (24% of wall time; 11% at 640x368). Render thread 61% busy = 18.5 ms CPU/frame: draws 7.2 ms ("sa material draw" 222 ms/s incl. "sa render pass" 98 incl. GL 80; "sa commit state" 15), ~10 ms in other queued calls (unknown: the q8 profiler in the next build names them). GPU-bound at full res, CPU-bound at 640x368; both near the edge.
- Kleiner fix verified: no "Late precache", no 335 ms tick.
- Fonts: dejavusans.ttf (740 KB) read 10x at startup, 27 TTF reads = ~1.5 s. Fixed in 920eca4d.
- Mid-game reads now on the io thread (sounds up to 1.3 MB whole-file loads, 100+ ms each) except: .ani animation blocks re-read on the server thread in 30 KB pieces (police_animations.ani, male_ss.ani) = data cache eviction after the load-time preload (mod_forcedata 1 loads all blocks). One such read waited 1,042 ms behind the io thread's sound burst while io ran one priority step higher: priority bump reverted (pin kept). Next: datacache size vs. a map's model data ("[vita] datacache:" line every 10 s in engine.log, next build); if it evicts, raise the limit or load anim blocks async on the Vita (mod_load_anims_async path exists: an animation starts a few frames late instead of stalling the server).
- Frame histogram at full res: almost all frames 33-100 ms during the intro (GPU), with 80-290 ms spikes = the stutters felt.
- Textures at full res: 12.2 MB loaded, VRAM free 38.9 MB (58 at 640x368); picmip 2 estimated +6.5 MB: fits VRAM; RAM heap 147 MB in use, large-block arena 46/72 MB.
- Refraction (glass) wrong at full res (user screenshots in test4/shots): windows show colored blobs. vitaGL's blit is a GPU shader blit (no CPU readback). To check: _rt_FullFrameFB size vs the 960x544 view rect, and whether 640x368 showed it too.

## Test 5 results (2026-10-27, 640x368, build e5b7dd93, long run to the roof; logs `vita-logs/2026-10-27-test5/`)
- 48.2 fps over 29,864 frames; 50% <=17 ms, 39% <=33, 10% <=50. Host frame 20.7, render thread 16.9, main waits 2.9.
- Queued-call profile (q8, names via nm): CStudioRender::DrawModel 255 ms/s + DrawModelStaticProp 102 ms/s = 7.4 ms/frame on the render thread (0.4 ms per model); IMatRenderContext (int,int) 94 ms/s at ~1,400 calls/s (identify: SetIntRenderingParameter? SetWindowSize?); IMesh::Draw(int,int) 71 ms/s; CRopeManager render 16 ms/s; ClearBuffers 14; CopyRenderTargetToTextureEx 12. Studio render split sections added (ddfbe56b) for the next run.
- Data cache: 38-39 of 40 MB in game = at the limit: anim blocks get evicted and re-read on the server thread. mod_load_anims_async rejected for now: ProcessPendingAsync only runs on the main thread and the server consumes the blocks on worker 0. Options: lock the precached models' anim blocks (datacache lock) and let vertex data evict instead; or raise the 40 MB (origin of 40 unknown: datacachesize default is 64; find the override).
- All mid-game slow reads were on the io thread (sound loads 20-150 ms, 1.2-1.3 MB ambient loops whole). The speech stutter mechanism: the mixer starts from the audio cache's first 0.125 s, then blocks for the whole-file read. Fix: stream sounds over 256 KB (vita_snd_stream_minsize), test 6.
- 6.6 s stall at the respawn/close-up: 2 compiles of eye_refract_vs20/ps20b (3.3 s each, cold): a shader the earlier runs never drew. Now in the map list; the general cover is the full precompile (upstream's menu run / Vita3K generation).
- Refraction garbage: single-mip RT sampled with a mip filter (ToGL fix b0253dfc).

## Test 6 results (2026-10-27, 640x368, build 3f7fc52c, trainstation_01 to 04 + restart; logs `vita-logs/2026-10-27-test6/`)
- G-Man speech clean (user): streaming big sounds (3f7fc52c) removed the mixer block. Engine-thread slow reads in play: none; io thread only.
- 44.8 fps over 28,270 frames (heavier maps than test 5), render thread 18.1, main waits 3.3; engine thread 96% busy = the binding thread now.
- Studio split: "sr render model" 292 ms/s = "sr mesh draw" 291 (1,060 mesh draws/s, 275 us each: ~115 us of it the material draw path, ~160 us per-strip bone loads and state), "sr skin lighting" 46, "sr eyeball draw" 44.5 (93/s: 0.48 ms per eyeball draw, software eyeball mesh), pose/decals negligible.
- Engine thread render phase per frame: 3d view 7.9 (opaque renderables 2.7, translucent 1.0, renderable lists 0.8, world lists 0.7, drawworld 0.4, ~2.3 unlisted), "en begin frame" 3.4 (unexplained: BeginFrame / VGUI Simulate / FrameBegin, split in the next build), "en end frame" 3.4 (= the wait), vgui 0.6.
- Stutters left: (1) "pick up that can" and the apartments: anim blocks re-read on the server thread (data cache 39/40 MB; the 40 MB cap is deliberate: coast maps overran the heap at 56 MB, engine/zone.cpp). Deep fix candidates: async anim blocks with ProcessPendingAsync made safe off the main thread, or a per-map cap that follows free heap. (2) First-time maps: d1_trainstation_04 compiled 7 shaders in 9.5 s (white screen after the arrest). Lists now cover 01-04; the general cover is the full precompile (upstream 0.1.2 PREPARE SHADERS, merge pending).
- Refraction fix (b0253dfc) in this build: user to confirm the apartment windows from afar.

## Merge (2026-10-27): upstream 0.1.2 into vita-dev = a383c8e5
Brings PREPARE SHADERS (main menu, all materials, ~20 min first run, resumable), physics crash fixes, FOV/controls, shader record, hang check. Both label schemes produce "label:none", cache keys unchanged (Vita3K: preload 38/38 from cache). Test 7 = this merge + begin-frame split; run PREPARE SHADERS first, then play: the first-time-map compile stalls (9.5 s in d1_trainstation_04) should be gone everywhere, and the per-map lists still preload at load.

## Test 7 (2026-10-27, merge build a383c8e5): crash after PREPARE SHADERS without restart
- PREPARE ran to completion (5,193 materials, 1,599 shaders, 990 s; heap +13 MB retained, vitaGL +11 MB), then d1_trainstation_01 was loaded in the same process and ~200 s later the engine thread crashed inside `_malloc_r` (data abort, far 0x000b000f) under operator new in CCallQueueExternal::QueueFunctorInternal, called from DrawModelExecute > SetModelShadowState > ClearAllShadows. Heap corruption, not the caller. Tests 4-6 (no PREPARE) ran 10-20 min each without a crash. Upstream's README requires a restart after a run; the menu now closes the game after a run (gameui/VitaMenu.cpp). The corruption itself is upstream's teardown (UncacheUnusedMaterials / VitaShaderPurgeUnused path): report with the dump (`vita-logs/2026-10-27-test7/psp2core-*.psp2dmp`, crash.log).
- Tools: core dumps parse with `~/code-projects/vita-refs/vita-parse-core` (pyelftools 0.29 in a local venv; util.py patched for Python 3), launcher ELF address = addr - ref + nm(WriteCrashLog) = 0x810027ac.
- Also seen: a model read on the render thread ("hl2_misc_002.vpk 217 KB, render thread") = data cache eviction of vertex data at draw time, the same 40 MB cap.

## Test 7b (2026-10-27, build e898a651, fresh process after PREPARE; logs `vita-logs/2026-10-27-test7b/`)
- 0 shader compiles in play across trainstation_01-03 (prepared cache); 44.0 fps over 21,576 frames, hist 41/43/15/1; render thread 18.9, main waits 3.0; no crash.
- Engine thread: "en render start notify" 148 ms/s = 3.5 ms/frame = nearly all of "en begin frame" (166): ClientDLL FRAME_RENDER_START (OnRenderStart: entity interpolation, client-side anims, simulate, bone setup, tempents, particles). Split added for test 8 ("cl interpolate", "cl view renderstart", "cl clientside anims", "cl simulate entities", "cl physics sim", "cl bone setup", "cl tempents").
- Stutters (user): "pick up that can", plaza drop, mid-stairs apartments = .ani reads on worker 0 (male_ss.ani, police_animations.ani; data cache 38/40 MB). Windows still wrong from afar at 640x368 after the single-mip sampler fix: that fix did not cover it; next check what the window material samples (refract: _rt_WaterRefraction? or a cubemap) and the sampler state it gets.
- Refraction, still open after b0253dfc: the Refract shader samples _rt_PowerOfTwoFB (1024x1024, CLAMPS|CLAMPT, filled by UpdateRefractTexture only when a renderable UsesPowerOfTwoFrameBufferTexture). Next checks: (1) does vitaGL honor sampler objects' min filter at draw (glBindSampler stores samplers[unit]; find where it's applied vs the texture's own filter), (2) is the copy actually reaching that texture on the Vita (log UpdateRefractTexture calls and the dest texture's GL name), (3) $bluramount sampling. Test 8 build (client render-start split) kept at vita-logs/hl2_vita_test8.vpk, not staged.
- Refraction, user's description (test 7b): a fixed screen-space bitmap of colored patches on black, independent of the scene = the pow2 frame copy never lands; the texture shows leftover memory (lightmap pages look like that). Copy path on the Vita: CMatRenderContext::CopyRenderTargetToTextureEx > ToGL GLMContext::Blit2 > glBlitFramebuffer (read FBO = back buffer, draw FBO = the 1024x1024 _rt_PowerOfTwoFB), vitaGL draws a quad into active_write_fb. Next: log Blit2 calls (src/dst names, rects, yflip) on the Vita; test by clearing _rt_PowerOfTwoFB to a solid color each frame (windows must turn that color); check vitaGL's glBlitNamedFramebuffer with a non-screen-sized draw framebuffer and the yflip variant.

## Test 7c (2026-10-27, build 82713560): PREPARE single-threaded
- Prepare again: 187 s, 163/163 heap walks ok, vitaGL retained 24 KB (11 MB when threaded), heap 60.2 MB (72.7). Play afterwards through trainstation_01-03: no crash. Conclusion: PREPARE's GL work racing the MatQueue thread was the heap corruption. Forced close reverted; heap walk kept. PR candidate for upstream (their crash class after a run).
- Refraction, user's colors: blue, green, red, teal, purple, black, white, yellow, cyan, as a hugely enlarged few-pixel image, yellow tint up close = the 8 corners of the RGB cube = a normalization cubemap or similar tiny procedural texture bound where the refract texture should be (sampler mismatch or the refract texture var bound to a default texture because cube maps are off), not leftover memory. Next: dump the bound textures per sampler for the window material (mat_texture_list / a one-off log in CShaderAPIDx8::BindTexture for materials using the Refract shader).
- Refraction root (2026-10-27, from the user's description "a few pixels blown up, static, fine up close, yellow tint near"): the Refract shader samples the power-of-two frame copy (TEXTURE_FRAME_BUFFER_FULL_TEXTURE_0 = the copy texture set by CBaseWorldView::DrawExecute = _rt_PowerOfTwoFB). That RT has a mip chain (D3D auto-mips); only level 0 is ever written by the copy and vitaGL never generates the rest, so from afar the GPU samples garbage small levels. Fix: ToGL samples render targets without mip filtering (extends b0253dfc to kGLMTexRenderable). "[vita] rt copy" log in CopyRenderTargetToTextureEx confirms the mip count. PR #17 opened for the single-threaded PREPARE.
- Test 8b (two PREPARE runs, 326/326 heap walks ok, 24 KB retained each; two play sessions in one process, no crash). Windows: "[vita] rt copy" logged zero copies the whole session: the frame copy never happens for the apartment windows. The engine copies only in R_DrawBrushModel (brush entities with MODELFLAG_FRAMEBUFFER_TEXTURE); the client's UpdateRefractTexture covers renderables; world refractive surfaces had no copy at all, so the Refract shader sampled whatever _rt_PowerOfTwoFB held (garbage fresh, black after a level change). Fix: once-per-frame copy in Shader_DrawTranslucentSurfaces when the world model has the flag; "[vita] frame copy flag" log at load names the brush models that carry it.
- Test 8c (ba3a34f1): windows correct from afar on a fresh start and from a loaded save (user), reached Alyx. 46.5 fps over 8,524 frames (trainstation_03/04), render thread 15.8, main waits 1.2. FRAME_RENDER_START split (174 ms/s): bone setup 70, client physics sim 58, simulate entities 51, tempents 30, particle sim 27, interpolate 14.5 ms/s. Next engine-thread targets: client-side PhysicsSimulate (1.2 ms/frame with few client physics objects) and the bone setup's main-thread share.
- Open question (8c): the windows are fixed on hardware, but neither "[vita] frame copy flag" (modelloader) nor "[vita] rt copy" (CopyRenderTargetToTextureEx) appears in engine.log, on hardware or in Vita3K, although both strings are in the shipped libraries and the log covers the loads. Either the copy reaches the hardware context through a different overload (CMatRenderContext::CopyRenderTargetToTexture > the 3-argument CopyRenderTargetToTextureEx) or the flag path differs from what I read. Resolve before offering ba3a34f1 upstream: add the log to all overloads and print the world model's flags at "in control".

## Branch cleanup (2026-10-27 evening)
vita-dev rewritten as a clean history (raw history kept as vita-dev-raw): TEMP memblock logging dropped, the forced-close guard and its revert dropped, shader-list pair squashed, IO-thread pair squashed, the two ToGL sampler fixes squashed, the engine frame copy kept separate, upstream merge redone with the same resolutions. Found while redoing the merge: the raw merge had kept the old `ivp` submodule pointer (cde5ff0c), so upstream 0.1.2's physics fix inside ivp (89c8ab48 "hull listener lists can no longer be corrupted; NaN safety net") was never in tests 7-8c. The clean branch takes it; the next build (test 8d) is the first with it.

## vitaGL gap map (2026-10-30, tests 18-19)
Every GL error vitaGL logs, resolved to its ToGL caller (return address in the error log, patch in the session scratchpad vgl-caller-diag.patch) and to the texture behind it (togl-gap-diag.patch):
- Sampler/texture parameter enums vitaGL lacks (MIN_LOD, BASE_LEVEL, MAX_LEVEL, COMPARE_MODE, MAX_ANISOTROPY, WRAP_R, CLAMP_TO_BORDER): GLMTexSamplingParams::SetToTarget/DeltaSetToTarget defaults. No visible effect found.
- GL_TEXTURE_3D: one texture, 'colorcorrection' 32x32x32 (BindTexToTMU). The GXM has no 3D texture type. None of the 78 maps places color_correction or env_projectedtexture: no effect in HL2.
- Depth textures: two 'depth-stencil surface' 640x368 D24S8; DEPTH/STENCIL texture attachments rejected (CGLMFBO::TexAttach). vitaGL gives every framebuffer its own depth buffer (gxm.c, DEPTHBUFFER_READY), so render targets still depth-test; only sampling depth would be lost, and no shadow depth texture is created.
- Half-float cubes: 'normalize' and 'normalizesigned' (A16B16G16R16F) rejected on upload, so they are empty. Only ps20 (non-b) shader paths sample them (NormalizeWithCubemap); we run ps20b. Possible exception: the eyes flashlight path.
- ES 2.0 coverage: 128 of 142 functions (missing: glBlendColor, glCompressedTexSubImage2D, glDetachShader, glGetRenderbufferParameteriv, glGetShaderPrecisionFormat, glGetTexParameterfv/iv, glGetUniformfv/iv, glIsBuffer, glIsShader, glSampleCoverage, glTexParameterfv, glValidateProgram). Khronos specs and headers in ~/code-projects/vita-refs/khronos.

## Night run 2026-10-30/31 (branch vita-mt = upstream/vita + new commits; tooling on vita-mt-test)
Bench: `-vitabench <script>` (vita-mt-test, engine/host.cpp) runs `cfg/<script>.txt` timed console lines after the level is in game and logs `[vita] bench <window>:` (frames, fps, median/p95/p99/worst, presented fps) over the bridge. Runner: `vita-logs/2026-10-30-night/bench.sh TAG VPK MAP SCRIPT [profile secs]` (EXTRA="..." adds launch options, SHOTS=1 grabs a screen; restores the user's config.cfg after each run; saves backed up in `save-backup/`).
Scenes: `vb_ts1` (d1_trainstation_01 setpos: turned out to be the G-Man intro close-up, GPU-bound, swap waits 4-9 ms/frame), `vb_ts2` (d1_trainstation_02 hall near the plaza: CPU-bound, engine ~85% and render ~85% busy, ~39 fps turning, ~25 fps in the idle view), `vb_coast` (d2_coast_03, 52-60 fps), `vb_town` (d1_town_01).
- Crash found and fixed: d1_town_01 crashed at its first frame 3/3 (+map): racing appends to g_PreviousBoneSetups from job threads (client commit "lock the threaded bone setup list").
- Worker 1 (core 2) never ran: equal priorities aren't time-sliced and the render thread on core 2 is 80-90% busy. Both workers now on core 1 (no fps change measured yet).
- Plaza profile (vdb): render thread flat over Source's per-draw path (`sa material draw` ~76 us/draw, ~150 draws/frame, ToGL flush + vitaGL draw only ~29 us of it); engine thread: TLS list walk ~4%, MP3 decode + mixing ~7%, SDL touch polling ~2%, cvar lookups ~1.5%, snapshot packing (deferred SV_SendClientUpdates on the main thread) ~5%.
- mat_queue_report -1: no CMaterialSystem::Lock stalls in the plaza. The handoff keeps one frame in flight (EndFrame waits for frame N-1 before queuing N); with both threads ~85% busy they take turns idling ("en end frame" waits 5-7 ms/frame). A 3rd queued context would absorb that (cost: one frame of latency, another queue's memory): not tried yet.
- Probe: mat_queue_mode 0 = 24 fps vs 39 queued (plaza turn window).
- Gotcha: mat_queue_mode is FCVAR_ARCHIVE: a launch option persists into config.cfg (bench.sh now restores the backup).

### Results (plaza vb_ts2 turn windows, alternating runs; base = upstream/vita + bone-list fix)
| Build | turn fps | turnback fps |
|---|---|---|
| base1 | 36.2-38.0 | 37.3-37.8 |
| fin1 (all commits, defaults) | 39.6-42.5 | 40.8-43.9 |
| fin1 + vita_queue_frames 2 | 43.5-44.5 | 42.8-44.0 |
Idle view (heavier): 20.4 -> 23.0 fps. d2_coast_03: idle 64.0 -> 68.4, turn 59.8 -> 61.3. Screenshots: static scene pixel-identical (only moving NPCs/Breencast differ). Memory: heap ~143 MB and free main 24-32 MB in both.
Measured and dropped: touch-read dedupe (a read is 11 us; the profile's 2.8% under sceTouchPeek is a sampling artifact), -O3 (+1%, within noise, +4 MB code).
Next candidates: facial flex at queue time on a worker (12% of the render thread in the plaza; the job has a whole frame to finish before the render thread needs it; needs a job-local vertex cache and the LOD at queue time); render thread per-draw Source cost (sa material draw ~76 us/draw, flat profile); SceGpuEs4User 3.6% of the render thread (inside the GPU user driver, not traced); deferred SV_SendClientUpdates ~5% of the engine thread (has to stay on the main thread: the local backdoor updates client string tables).
- Checked and rejected: TPIDRURO (mrc c13,c0,3) as a thread identity: 13 ns a read (sceKernelGetThreadId 31 ns, pthread_self 198-230 ns), but threads created one after another get the same value (the TLS area is reused; UIDs differ), so a cache keyed by it could hand a dead thread's values to a new thread.
- Load tail profiled (d1_town_01, "end of load" 13.7 s, engine thread, vdb 14 s from material precache start): ~20% in kernel I/O calls (samples on import stubs), lightmaps (ComputeLightmapFromLightstyle, LightmapBitsToPixelWriter_LDR, CImagePacker) ~5%, static prop lighting (RecursiveLightPoint, FindIntersectionAtSurface, ComputeModelVertexLightingOld) ~7%, texture uploads 0.9 s, reads 3.8 s. Static prop lighting per prop is a candidate for the job pool (cores 1-2 idle during loads), worth ~1 s.
