# Fork series (HL2 PS Vita port)

This fork is a layered patch stack on top of [LargeVegetable/source-engine](https://github.com/LargeVegetable/source-engine), branch `vita`. The trunk branch `vita-next` is upstream plus the commits below, in this order. It is rebased onto every upstream release; nothing here is merged in. Anything in it is free for upstream to take, up to the whole stack.

## Layers

| Layer | What | Goes upstream? |
| --- | --- | --- |
| 1 | Open pull requests, exactly as filed | yes, under review |
| 2 | Candidates: generic fixes, ready to be offered after one A/B on the current upstream | when wanted |
| 3 | Needs a vitaGL change that upstream vitaGL doesn't have yet (see `VITAGL_PIN`) | after vitaGL has it |
| 4 | Fork-only and experimental work (off by default where it changes behavior) | maybe later |
| 5 | Tooling and notes: test builds, the debug bridge mirror, ledgers, host tests | no |
| 6 | Instrumentation: `-vitadebug` / `+vita_profile` profiling, `-vitabench` (always last) | no |

Release builds don't carry the layer 6 logging: it only runs with `-vitadebug` or `+vita_profile`.

## Commits

Commits are listed by subject, since hashes change at every rebase. "Verified" is the last hardware check (PS Vita Slim, FW 3.65, SD2Vita) and what it measured.

| # | Layer | Commit | Status | Verified | Needs |
| --- | --- | --- | --- | --- | --- |
| 1 | 1 | client: lock the threaded bone setup list (crash entering Ravenholm) | PR #25 | 2026-10-31: d1_town_01 crashed at its first frame 3/3 before, 0 after | |
| 2 | 1 | studiorender: faster software flex (NEON accumulate, per-mesh renormalize, prefetch) | PR #26 | 2026-10-31: render thread 75 to 66 % in G-Man's close-up | |
| 3 | 1 | tier0: faster thread identity and thread locals on the Vita | PR #27 | 2026-10-31: TLS list walk was 3-4 % of the engine, render and server threads | |
| 4 | 1 | jobthread: both job pool workers on core 1 on the Vita, worker 1 one priority step up | PR #28 | 2026-10-31: engine thread 72-79 to 66-77 % busy | |
| 5 | 1 | vstdlib: hash index for console command and variable lookups | PR #29 | 2026-10-31: FindCommandBase was 1-2 % of the engine thread | |
| 6 | 1 | togles: alpha test discard only in a pixel shader variant for alpha-tested draws (Vita) | PR #30 | 2026-11-02: +17-47 % at 640x368, +39-56 % at 960x544 (5 scenes, 2 runs each); cold PREPARE 0 failures | |
| 7 | 1 | togles: smoke sprites with their work per vertex, specialized vertexlit_and_unlit_generic pixel shaders (Vita) | PR #32, stacked on #30 | 2026-11-10: wall crash 188 to 88 ms a frame (960x544); smoke on vs off at most 3/255 on 0.01 % of pixels | vitaGL PR LargeVegetable/vitaGL#1 (sRGB decode) |
| 8 | 2 | shaders: record each map's shader pairs, create them at its next load; save them when quitting | local | 2026-10-27 (test 2): 63 shaders preloaded in 0.7 s during the d1_trainstation_01 load, 0 compiles in play. Re-check next to upstream's PREPARE SHADERS | |
| 9 | 2 | materialsystem: vita_queue_frames 2 lets the engine queue two frames ahead (Vita, off by default) | local | 2026-10-31: plaza turn 39.6-42.5 to 43.5-44.5 fps with 2 | |
| 10 | 2 | client: AR2 explosion dust ages in real time when frames are slow (Vita) | local | 2026-11-03: slow stretch of the wall crash 30 to 20 s | |
| 11 | 3 | client, togles: AR2 explosion dust drawn at low resolution | local | 2026-11-06: wall crash worst window 250 to 47 ms a frame (960x544); looks right. Playtest pending | vitaGL fork 7f85dbc, 96358ff |
| 12 | 4 | engine: optional sound mixing on its own thread on the Vita (snd_mix_async 1, off by default) | local, experimental | 2026-10-31: mixing 2.5-2.9 to 0.8 ms of the engine frame; known unlocked paths, see the commit | |
| 13 | 5 | launcher: A/B test builds (HL2_VITA_TEST, HL2_VITA_VGL_MEM, HL2_VITA_RES) | tooling | in use | |
| 14 | 5 | launcher: mirror the boot log and vitaGL's messages into the vdb debug bridge | tooling | in use | vdb (optional at run time) |
| 15 | 5 | vita: track the working ledgers (improvement entry points, GPU research) | notes | | |
| 16 | 5 | studiorender: host test for the NEON flex loops | tooling | host only | |
| 17 | 5 | vita: fork series and vitaGL pin | notes | | |
| 18 | 6 | vita profile: -vitadebug and +vita_profile instrumentation | instrumentation | in use | |
| 19 | 6 | vita bench: -vitabench timed scripts, startup micro-benchmarks and a GPU line | instrumentation | in use | vitaGL fork 8128043 |

## Working rules

- **Upstream release:** rebase `vita-next` onto the new `upstream/vita` (rerere on), then `git range-diff old-base..old-tip new-base..new-tip`. A commit whose code area changed upstream gets its "Verified" cleared until it's re-measured. Commits upstream merged drop out as empty; mark them merged here.
- **Cutting a PR:** only from layers 1-2. Branch `pr/<topic>` from `upstream/vita`, cherry-pick the one commit, re-run its own A/B on the current upstream, then file it. Layer 3 waits until upstream vitaGL has the change (or an open vitaGL PR the port PR can name).
- **New work:** a fix goes into the lowest layer it fits, as one commit with its rationale and measurements. Changes to an existing commit are fixups folded into it, not new commits on top.
- **Experiments:** branch off the trunk; when done, fold into a commit or drop. Dead experiments are kept as `archive/*` tags, not branches.
- **Code from elsewhere** keeps its author: cherry-picks and ports carry `(cherry picked from commit <sha> in <url>)` or `(ported from ...)` trailers, notes in `[highda: ...]`.
- **Ledgers** (`IMPROVE-ENTRYPOINTS.md`, `GPU-LEDGER.md`) hold measurements, root causes and ideas. They don't discuss other ports' developers, channels or builds.
