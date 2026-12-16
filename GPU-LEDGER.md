# GPU ledger (HL2 Vita port)

Untracked research ledger, 2026-11-01. Read-only research: nothing here has been built or run on the device yet.
Stack: stdshaders (vs20/ps20b) -> ToGL (`togles/linuxwin/dx9asmtogl2.cpp` emits GLSL, `vita_glsl.cpp` downgrades it to ES 1.00) -> vitaGL fork (`~/code-projects/vitaGL`, branch hl2-vita-rebase, GLSL -> Cg -> libshacccg) -> GXM -> SGX543MP4+ at 222 MHz.
Confidence: **H** = read in code or measured directly, **M** = inferred from code plus measurements, **L** = hypothesis that needs a test.

## Summary

1. **All pixel shaders contain `discard`** (H). ToGL appends `if( gl_FragData[0].a < alpha_ref ) { discard; }` to every fragment shader, whether alpha test is on or not (`dx9asmtogl2.cpp:3944`; the guard tests `bVertexShader`, which is a pointer and so always true). On a PowerVR TBDR, a shader that can discard loses hidden surface removal (HSR) for its draw. With every draw like that, the GPU shades the overdraw it would normally skip. This is the most likely reason the GPU needs ~10 ms per frame at 640x368 for only 50-60 draws (d1_town_01, d1_trainstation_02). The fix keeps the image identical: emit the discard only for draws that have alpha test on. **Top candidate.**
2. **Every scene loads and stores depth and stencil, and every FBO has its own depth and stencil buffer** (H). vitaGL is built with `STORE_DEPTH_STENCIL=1` (`build-hl2.sh`). Its depth format is 32-bit float plus separate 8-bit stencil, 5 B/px (`gxm.c:556`), with force load and force store on every surface (`gxm.c:566-569`). Blit-only targets get a depth buffer too, for example the 1024x1024 `_rt_PowerOfTwoFB` (5 MB of VRAM). Each frame copy then moves about 10 MB of depth traffic to copy a 640x368 color region. The fix is to load only when a scene is resumed, and to give blit or clear-only targets no depth. The image stays the same.
3. **The display render target allows 1 scene per frame** (H for the setting, L for the cost). `gxm_display_rt_size = 1` (`gxm.c:124`), but frame copies (glass refraction, the intro, monitors) split the display into 2-5 scenes. vitaGL already has an API for this (`vglSetupRenderTargetScenesNum`), so a launcher one-liner can test it.
4. **The sRGB write emulation costs per-pixel ALU on nearly every draw** (H). Almost all world and model shaders turn sRGB write on (`lightmappedgeneric_dx9_helper.cpp:622`, `vertexlitgeneric_dx9_helper.cpp:635`, ...). Each pixel then pays 3x `log`, 3x `exp`, a multiply and a `mix` (`dx9asmtogl2.cpp:3937-3942`). The math is always executed, even for draws where `flSRGBWrite` is 0. Lossless trims are possible. GXM hardware gamma (`sceGxmColorSurfaceSetGammaMode`) is a bigger option to investigate.
5. **Which scenes are GPU-bound at 640x368** (H, from swap waits; vsync is off, since d1_town_01 presents 92.8 fps): G-Man intro ~18 ms GPU/frame, d2_coast_03 ~16-17 ms, d1_trainstation_02 vbench spot ~11-13 ms, d1_town_01 ~10-11 ms, d3_c17_07 ~7-11 ms. The plaza (vb_ts2) is CPU-bound, so its GPU time is unknown. **vb_ts1 is not representative of gameplay**: it measures the intro's special multi-pass compositor (two full scene renders, two frame copies, full-screen blend passes).
6. **960x544** costs ~20 MB more VRAM (measured: 36-39 MB free vs 57-60 MB) and no main RAM by design. Test 4 measured 33 fps in the intro (swap waits 9.3 ms/frame). Scaling today's GPU times by up to 2.2x puts town, c17 and trainstation_02 at ~20-28 ms GPU/frame. Native resolution therefore needs items 1-3 first. A hybrid (3D at 640x368, HUD and text at 960x544) fixes the unreadable captions without the fill cost.

## 1. Where the GPU time goes

### 1.1 Measured GPU-bound windows (640x368, night run 2026-10-30)

Method: the swap wait per frame between two `perf @` lines, i.e. `delta swap s / delta swap count`. vglSwapBuffers blocks in `sceGxmDisplayQueueAddEntry` (`vitaGL/source/gxm.c:993`) once 2 frames are pending (triple buffering, `gxm.c:48`). Vsync does not cap the rate: d1_town_01 runs at 92.8 fps (`v_fin1_town.log` "bench turn: 1113 frames in 12.0 s, 92.8 fps"). So a swap wait that stays above ~1 ms means the GPU is the limit, and the GPU frame time is about equal to the host frame time. Script: `scratchpad/gpu/swap.py` (session scratchpad).

| Scene (log) | Draws/frame | Host frame | Swap wait/frame | Render thread busy | Reading |
|---|---|---|---|---|---|
| G-Man intro, turn (`vp_ts1.log` @81) | 18 | 17.9 ms | 7.0 ms | 60% | GPU ~18 ms for 18 draws |
| G-Man intro, idle/turnback (`vp_ts1.log` @91/@101) | 34-84 | 18.9-25.9 ms | 4.1-4.2 ms | 76-79% | GPU-bound, CPU close |
| d1_trainstation_02 vbench spot (`b0a.log`, `b0b.log`) | 31-42 | 9.4-12.8 ms | 4.0-7.2 ms | 39-57% | GPU ~10-13 ms |
| d1_town_01 (`v_fin1_town.log`, `bone1_town.log`) | 49-61 | 9.4-11.2 ms | 2.0-2.7 ms | 71-75% | GPU ~10-11 ms |
| d3_c17_07 (`b0_c17.log`) | 34-63 | 7.4-11.2 ms | 1.5-2.6 ms | 60-81% | GPU ~7-11 ms |
| d2_coast_03 (`b1_coast.log`, `v_fin1_coast.log`) | 134-161 | 16.1-18.8 ms | 1.8-2.5 ms | 80-87% | GPU ~16-17 ms, tied with CPU |
| Plaza vb_ts2 (`vp_ts2.log`, all ab/qf/qg logs) | 142-310 | 21-48 ms | 0.0-0.5 ms | 80-95% | CPU-bound; GPU time hidden |

The key number: 10-13 ms of GPU time for 30-60 draws at 640x368 (235k pixels). As a rough budget, SGX543MP4 at 222 MHz has 16 USSE pipes, about 35M pipe-cycles in 10 ms, so ~150 cycles per screen pixel. Simple lightmapped shaders without bump or specular should not need that, unless overdraw is shaded or fixed per-scene costs are large. Both suspects are covered below (M).

### 1.2 Fragment shader cost

- **Universal discard** (H for presence, M for impact). `dx9asmtogl2.cpp:3925` and `:3944` add the `alpha_ref` uniform and the discard line whenever `m_iFragDataCount && bVertexShader`. `bVertexShader` is the `bool *` parameter of `TranslateShader` (`:3175`), so the condition holds for every pixel shader. `glmgr_flush.inl:488-494` sets `alpha_ref = 0.0` when alpha test is off, so nothing is ever discarded, but the compiled program still uses discard. GXM derives a fragment program's pass type from discard use. The GPU then treats every draw as punch-through: HSR cannot remove hidden fragments before shading, and each such draw forces pending visible fragments in the tile to be shaded first. Example output: the `if( gl_FragData[0].a < alpha_ref ) { discard; }` line in `scratchpad/imposter.glsl:100`.
- **sRGB write suffix** (H). `dx9asmtogl2.cpp:3935-3942`: `log`, a multiply by 0.454545, `exp` and a `mix` with uniform `flSRGBWrite`, on every pixel shader except `engine_post` (`dxabstract.cpp:3911-3918`, since `m_hasGammaWrites` is false). sRGB write is on for lightmappedgeneric, vertexlitgeneric, eyes, eye_refract, particles, cables, the intro effect and most others (`materialsystem/stdshaders/*`, grep EnableSRGBWrite). That is 6 transcendental scalar ops plus ~4 ALU ops per pixel. For a base x lightmap x fog shader of ~10-15 instructions, this is a large share (M). Note that this is pow(x, 1/2.2), not the sRGB curve that PC D3D9 hardware writes, so dark tones already differ slightly from PC.
- **Precision** (H). ToGL writes `precision highp float` (`dx9asmtogl2.cpp:3290`, `:3296`), and vitaGL's translator strips all precision qualifiers anyway (`vitaGL/source/utils/glsl_utils.c:1349-1356`, `shaders/glsl_translator_hdr.h:129-131`). So every shader runs fully in fp32. The only alternative vitaGL offers is all-or-nothing `vglUseLowPrecision` (`custom_shaders.c:4134`, which maps every float to half): lossy.
- **Fog** (H). ps20b computes range fog per pixel: about 5 ALU ops (`imposter.glsl:83-93`). It is small, and it cannot be removed without changing the look.
- **Branching**: the generated code has no dynamic branches in the samples. Static combos are compiled out by Source. Not a cost driver (M).
- **Compiler settings** (H): `SHARK_OPT_FAST` (O3), fastmath on, fastprecision off (`custom_shaders.c:290-293`).

### 1.3 Fill rate and overdraw

- **Without HSR, overdraw is paid in full** (M; follows from 1.2). Source sorts opaque world draws by material, not front to back, so on a TBDR it relies on HSR for free overdraw removal.
- **The G-Man intro is a compositor** (H, `game/client/viewrender.cpp:2833-2990`, `ViewDrawScene_Intro`). It renders the world twice (player view and camera view, each with color and depth clears). After each render it copies the frame (`UpdateScreenEffectTexture`, i.e. `CopyRenderTargetToTexture` -> ToGL `Blit2` -> vitaGL `glBlitNamedFramebuffer`, which draws into another FBO). It then clears and draws one full-screen quad per blend pass with `scripted/intro_screenspaceeffect`, plus the glow overlays. Screenshot: `vita-logs/2026-10-30-night/v_base1_ts1_tb.png` (translucent giant G-Man over the station). That is why 18 draws can cost ~18 ms. A gameplay scene must not be optimized against this one.
- Translucent layers, particles and HUD: few in the measured scenes (particles 0 in vb_ts1; the plaza is CPU-bound). Not a demonstrated driver yet (L).
- Clears (H): vitaGL's `glClear` draws a full-screen quad inside the current scene (`misc.c:643-720`). On a TBDR with HSR an opaque clear is almost free. With discard everywhere, the clear quad is still opaque (vitaGL's own shader), so it is fine.

### 1.4 Render-to-texture passes

- Already off by Vita defaults (H, `engine/host.cpp:2003-2025`): water reflection and refraction, shadows (render-to-texture and depth), 3D sky, bloom, HDR (`mat_hdr_level 0`), motion blur, color correction, projected flashlight. Forced in `CMaterialSystem::OverrideConfig` (`materialsystem/cmaterialsystem.cpp:2168-2191`): no HDR, no AA, no shadow depth texture.
- Still present: the **refraction frame copy** for glass (`_rt_PowerOfTwoFB`, 1024x1024 RGBA8, `engine/matsys_interface.cpp` CreatePowerOfTwoFBTexture; copied once per frame when the world has refractive surfaces, the fix ba3a34f1), **monitors** (`_rt_Camera` 256x256 for Breencast screens), the **intro copies** (`_rt_FullFrameFB`, `_rt_FullFrameFB1`, screen size) and **vgui 3D painting**.
- **Cost of a frame copy in vitaGL** (H for the mechanism, M for the bytes): `glBlitNamedFramebuffer` (`framebuffers.c:818-935`) calls `scene_reset()`, which ends the display scene and begins a scene on the destination FBO, draws one textured quad, and the next draw begins the display scene again. Each switch is one `sceGxmEndScene` plus one `sceGxmBeginScene` (`gxm.c:615-760`). With STORE_DEPTH_STENCIL each begin loads and each end stores the whole depth and stencil surface (section 1.6). Per copy into `_rt_PowerOfTwoFB` at 640x368: display depth+stencil store and reload 2 x 1.23 MB, destination depth+stencil load and store 2 x 5.2 MB. That is ~13 MB of traffic to copy 0.94 MB of color (M). Each scene also has fixed firmware and tiling setup (L, unmeasured).
- ToGL keeps one persistent blit FBO per destination texture (`togles/linuxwin/glmgr.cpp:1144-1160`, `m_pBlitDstFBO`). No re-attach churn: good. But each one gets its own vitaGL depth buffer.

### 1.5 Vertex work

- Low draw and vertex counts (16-310 draws). Skinning runs in the vertex shader (`vcbones`). No evidence of vertex-bound frames (L).
- Unused varyings: vertex shaders write `vFogCoord` and `vColor0` even when the pixel shader does not read them (`imposter.glsl:41-44` vs the fragment inputs). Each extra vec4 output adds 16 B per vertex to the parameter buffer. Minor (L).
- The "not full VBO" per-draw vertex copy (IMPROVE-ENTRYPOINTS.md entry 2) is a CPU cost, not a GPU one.

### 1.6 Depth and stencil handling

- Format DF32M + S8 (H, `gxm.c:556`): 4 B depth + 1 B stencil per sample. The tile-aligned height makes 640x368 surfaces 640x384.
- Every FBO gets a hidden depth buffer with stencil (H, `framebuffers.c:216-221` "HL2 Vita: always give the hidden depth buffer a stencil buffer"; lazily created at the first scene, `gxm.c:684-689`). Blit and clear-only targets included.
- Force load and force store on every depth surface (H, `gxm.c:566-569`, from `STORE_DEPTH_STENCIL=1` in `build-hl2.sh`). This fixed a real bug: depth lost across mid-frame render target switches, so things showed through walls. It also costs a full depth+stencil read at the start and write at the end of every scene, including the first scene of a frame, which Source clears anyway.
- Without force load, GXM fills depth from the surface's background value. That clear is free (`sceGxmDepthStencilSurfaceSetBackgroundDepth`, `psp2/gxm.h:1505-1509`).
- The "M" mask bit of DF32M serves vitaGL's scissor emulation (`vgl.c:354` mask-update program). That ties the format choice to scissor handling.

### 1.7 Textures

- `mat_picmip 3` (1/8 per axis), and OverrideConfig keeps it at least at 2. Textures in game take 22 MB including render targets (`vp_ts1.log` "textures 21981 KB"). DXT1/DXT5 stay compressed and swizzled on the GPU (`vitaGL/source/textures.c:814-826`, `utils/gpu_utils.c` swizzled uploads). Texture bandwidth is not a plausible bottleneck at this picmip (M).
- Uncompressed textures (lightmap pages, RGBA8 UI) are **linear** in vitaGL (`utils/gpu_utils.c:461`, `:1019`). Linear layout samples worse than swizzled, but lightmaps are heavily magnified. Low priority (L).
- sRGB decode runs in hardware through the GXM texture gamma mode (`custom_shaders.c:931+`, `vglSetTexGammaMode`). Free.

### 1.8 GXM scene and sync overheads

- Scenes per frame are not counted anywhere. Expected per frame: 1 normally, 3 with a glass refraction copy (display, copy target, display again), 5+ in the intro, plus monitor scenes on Breencast maps (M).
- The display render target is created with `scenesPerFrame = 1` (H, `gxm.c:124`, `:486`). Shared FBO render targets get 8 (`gxm.c:26`, `:191`). GXM sizes a render target's internal ring by this number. Running more scenes on it in a frame than declared is the documented "expected number of scenes" case (`psp2/gxm.h:1370`) and plausibly serializes or waits in `sceGxmBeginScene` (L).
- `SceGpuEs4User` takes 3.6% of the render thread's CPU (IMPROVE-ENTRYPOINTS.md, night run). That is GXM user driver time, part of it scene begin and end.
- MSAA is off (H by arithmetic). The VRAM used at vitaGL init differs by 4,422 KB between 960x544 (85,896 KB free, test4 swap 0) and 640x368 (90,318 KB free, `vp_ts1.log` swap 0). Without MSAA the expected difference is 3,072 KB of display buffers plus 1,380 KB of depth+stencil = 4,452 KB. 4x MSAA would add another ~4 MB.
- vglSwapBuffers GC: `SINGLE_THREADED_GC=1` runs the garbage collector inside the swap (CPU, render thread).

## 2. Improvement candidates, ranked

Measure each with `vita-logs/2026-10-30-night/bench.sh`. Use **GPU-bound gameplay scenes**: `vbench` on d1_trainstation_02 (b0a/b0b spot), `vb_town`, `vb_c17`, `vb_coast`. Use `vb_ts1` only as the worst-case compositor scene. Metrics: swap wait ms/frame (as in 1.1), bench fps median/p95, and the instrumentation in 2.0. Alternate builds, 2+ runs each, and compare only runs whose `draw state per frame` matches.

### 2.0 Instrumentation first (diagnostic, `-vitadebug` only, no visual change)
- **Scenes per frame**: count `sceGxmBeginScene` per frame in the vitaGL fork, split into display vs FBO and by FBO size, and print it on the `draw state per frame` line. `gxm.c:615-760`.
- **GPU frame time independent of CPU**: for CPU-bound scenes the swap wait hides the GPU time. Option A: every 64th frame, `glFinish()` right after the swap and log the time it takes (that frame's GPU tail). Option B, more exact: in the vitaGL fork, timestamp each frame's last `query_fence` value when it is reached, polled at the next swap. Logged as "gpu ms/frame".
- **Log the msaa argument** in `__wrap_vglInitExtended` (`launcher_vita/main.cpp:209`) to make the MSAA inference above certain.
- Razor GPU live metrics (`HAVE_RAZOR`, `gxm.c:895-985`: fragment job time, pixels before and after HSR) need devkit modules. On retail, only salvage capture through `ur0:data/librazorcapture_es4.suprx`, which needs Sony's PC viewer. Not practical.

### 2.1 Emit discard only for alpha-tested draws (lossless). Expected gain: high (L until measured). Risk: medium
- **Diagnostic first** (lossy, off by default): flag `-vita_nodiscard` drops the line at `dx9asmtogl2.cpp:3944`. Alpha-tested fences and foliage then render as solid blocks. A drop in swap wait in town and trainstation_02 sizes the prize. It needs its own shader cache directory, because the GLSL text changes and with it the cache hash (`custom_shaders.c:2140`).
- **Real fix**: in the translator, emit a marker instead of the discard line (e.g. `//ALPHATEST`). `CGLMShaderPair` (`togles/linuxwin/cglmprogram.cpp:~840-905`) links the plain variant by default and links a second, discard variant lazily the first time the pair is drawn with `m_AlphaTestEnable` on. `glmgr_flush.inl:488-494` selects the variant per draw. Alpha func: Source uses GREATEREQUAL, so `a < ref` stays correct.
- Consequences: new shader cache keys (one first-run compile pass; PREPARE SHADERS and the per-map lists need the variant recorded, e.g. a suffix in the `vita_shaders/<map>.cfg` entries). About 2x GL programs only for alpha-tested materials. Limits: 1024 programs, 4096 shaders (the swap log shows 42/1024 in use).
- Where: `togles/linuxwin/dx9asmtogl2.cpp`, `cglmprogram.cpp`, `public/togles/linuxwin/cglmprogram.h`, `glmgr_flush.inl`, `materialsystem/shaderapidx9/vertexshaderdx8.cpp` (lists). ToGL only, no vitaGL change: fine for a port PR.

### 2.2 Display render target scenes per frame (lossless). Expected gain: low to medium (L). Risk: low
- One line before vitaGL init: `vglSetupRenderTargetScenesNum(4, 1)` (API in `vitaGL/source/vitaGL.h:1314`, implementation `gxm.c:1089`) in `__wrap_vglInitExtended` (`launcher_vita/main.cpp:209`). Also try 8.
- Measure: vb_ts1 (5+ scenes) and a glass scene: swap wait plus render thread busy, since a wait inside BeginScene shows up on the render thread, not in the swap.
- Cost: driver memory for the render target (small). Launcher-only change: fine for a port PR.

### 2.3 Depth/stencil load and store policy (lossless). Expected gain: medium in scenes with copies, plus VRAM. Risk: medium
- (a) **No depth for blit and clear-only FBOs**: begin the scene with a NULL depth surface until the first draw that tests or writes depth or stencil. Allocate on demand at that point, which needs an EndScene and BeginScene. Simplest version: blits never trigger the allocation (`framebuffers.c:832` calls `scene_reset`; `gxm.c:684-721`). Saves 5.2 MB of VRAM for `_rt_PowerOfTwoFB` (1024x1024) and ~1.2 MB per screen-size copy target at 640x368 (2.6 MB at 960x544), plus that traffic on every copy.
- (b) **Force load only on resume**: keep a per-framebuffer "depth stored this frame" flag, set at scene end and cleared at swap. At BeginScene, use force-load only when the flag is set; otherwise GXM's free background clear applies. Store stays on (the scene that will be resumed is unknown at begin time). Removes the useless depth load of every frame's first display scene and of every one-scene FBO.
- (c) Later: also skip the store for the last scene before a swap. This needs deferring BeginScene until the first draw, or a double descriptor.
- Verify against the original bug: Barney/glass/Breencast monitors with nothing showing through walls (the reason STORE_DEPTH_STENCIL was added).
- vitaGL fork patch, so it cannot be a dependency of a port PR (cross-library policy): keep local until vitaGL upstream has it.

### 2.4 sRGB suffix trims (lossless or near-lossless). Expected gain: low to medium. Risk: low to medium
- (a) Lossless: when the pair's `flSRGBWrite` is 0, use a variant without the suffix; when it is 1, drop the `mix` and use `exp2(log2(x) * 0.454545)`. Variant selection works like 2.1 and combines with it. Gain: the `mix` plus ln-scale multiplies on sRGB draws (small); the whole suffix on non-sRGB draws (few).
- (b) Investigate: GXM hardware gamma write (`sceGxmColorSurfaceSetGammaMode(..., SCE_GXM_COLOR_SURFACE_GAMMA_BGR)`, `psp2/gxm.h:338-343`, `:1517`) on the display and RT color surfaces. It removes the suffix entirely and applies the real sRGB curve, which is closer to PC D3D9 than pow 1/2.2. Open questions: how blending behaves on a gamma surface, and that sRGB-off draws (vgui, eyeglint, DecalModulate, bik) would need an inverse in the shader or a scene split. First test: a screenshot diff on a static scene.
- (c) Lossy, off by default: compute the suffix in half precision (8-bit output, so errors stay below one LSB in most of the range). Needs vitaGL translator support for per-variable precision (see 4).

### 2.5 G-Man intro compositor (lossless). Expected gain: intro only. Risk: medium
- Skipping the `ClearBuffers(true,true)` before the blend passes is not possible (the passes add onto black). The scene splits from the two copies are inherent. Options: render the second view straight into `_rt_FullFrameFB1` instead of rendering and then copying (saves one copy and one split). Low priority, since the scene lasts ~2 minutes once per game.

### 2.6 Lower-value items
- Uncompressed lightmaps as swizzled textures (`utils/gpu_utils.c:461`): L, low.
- Strip unused vertex outputs in `vita_glsl.cpp` when the paired pixel shader does not read them: L, low (parameter buffer bandwidth).
- S8D24 depth (4 B instead of 5 B, matches PC D3D9's D24S8): conflicts with vitaGL's mask-bit scissor emulation, so it needs a scissor path without the mask. Low.

### Lossy ideas (off by default, clearly marked)
- `vglUseLowPrecision(GL_TRUE)` (every float as half). Texture coordinates on 512+ textures and depth-derived math will band. Experiment only, with a separate cache path.
- `vglSetupRuntimeShaderCompiler(..., fastprecision=1, ...)`. The cache hash covers only the source text (`custom_shaders.c:2140`), so **use a separate shader cache path**, or stale binaries mix in.
- sRGB encode as `sqrt` (gamma 2.0): visible in darks.
- Per-vertex fog for ps20b. Changes the fog on large polygons.
- Dynamic resolution, or 720x408 (a hardware-scaled mode, 1.25x the pixels of 640x368).

## 3. Full resolution 960x544

### 3.1 What the 960x544 tests showed
- Test 4 (2026-10-27, build c2eb5394, `vita-logs/2026-10-27-test4/`): 33.0 fps, host frame 30.3 ms, swap wait 9.3 ms/frame (24% of wall time vs 11% at 640x368). Render thread 61% busy (18.5 ms CPU). Almost all intro frames took 33-100 ms. GPU-bound at full res, CPU-bound at 640x368 (IMPROVE-ENTRYPOINTS.md "Test 4 results").
- Earlier attempt: "the render thread waited 6-15 ms a frame at the swap" (`launcher_vita/main.cpp:92-97`).
- The glass refraction artifacts seen at 960 were later fixed for all resolutions (b0253dfc, ba3a34f1). Re-check them at 960.
- Rough split of the intro GPU frame (L, two builds and windows differ): 18 ms at 640 and ~30 ms at 960 fit ~8 ms fixed plus ~10 ms that scales with pixels (x2.21).

### 3.2 Expected GPU cost at 960x544 (x2.21 pixels)
| Scene | GPU at 640x368 | Fill-bound estimate at 960x544 | Note |
|---|---|---|---|
| d1_town_01 | 10-11 ms | 16-24 ms | 40-60 fps, GPU-bound |
| d1_trainstation_02 vbench spot | 10-13 ms | 17-28 ms | GPU-bound |
| d3_c17_07 | 7-11 ms | 12-24 ms | |
| d2_coast_03 | 16-17 ms | 26-37 ms | GPU-bound, below 40 fps |
| Plaza (vb_ts2) | unknown (CPU-bound) | unknown | needs the GPU timer (2.0) |
| G-Man intro | ~18 ms | ~30 ms measured (test 4) | |
The low end assumes ~40% of today's GPU time is fixed (scene, vertex, depth load/store); the high end assumes everything is fill-bound.

### 3.3 Memory
| Item | 640x368 | 960x544 |
|---|---|---|
| Display buffers (3, each aligned to 1 MB, `gxm.c:508`) | 3 MB | 6 MB |
| Display depth+stencil (5 B/px, tile-aligned) | 1.23 MB | 2.61 MB |
| Each screen-size RT color (RGBA8: `_rt_FullFrameFB`, `_rt_FullFrameFB1`, ...) | 0.94 MB | 2.09 MB |
| Each screen-size FBO's hidden depth+stencil | 1.23 MB | 2.61 MB |
| `_rt_PowerOfTwoFB` color + hidden depth+stencil (fixed 1024x1024) | 4 + 5.2 MB | 4 + 5.2 MB |
| MSAA | none | none |
Measured in game (same scene; test4 vs test5): vitaGL free VRAM 36-39 MB vs 57-60 MB (about -20 MB); texture counter (RTs included) 31.0 vs 22.0 MB. VRAM is not the constraint: 36 MB free still covers `mat_picmip 2` (+6.5 MB). Main RAM should not change with render size (vitaGL surfaces live in CDRAM, `utils/gpu_utils.c:116-118`). Test 4's heap was 144-148 MB vs 134-141 MB in test 5, but those are different builds and the cause is unconfirmed. Check it with one A/B on the same build, since free main RAM (24-32 MB) is the tight budget. 2.3(a) gives back ~5-8 MB of VRAM at either resolution.

### 3.4 What has to change
- Launcher: nothing required. `-w 960 -h 544` in commandline.txt or `HL2_VITA_RES=960x544` in `launcher_vita/build.sh:67-71` works (test 4). Making it the default means changing `VITA_DEFAULT_W/H` (`launcher_vita/main.cpp:99-100`).
- vitaGL: nothing required. `MAX_SHARED_RT_SIZE` 1024 (`gxm.c:179`) covers 960-wide targets; the parameter buffer default (16 MB) is ample for these draw counts.
- ToGL: nothing required. `_rt_PowerOfTwoFB` (1024x1024) still holds a 960x544 frame copy.
- Prerequisites for playable frame rates: 2.1 (discard), then 2.3 and 2.2, measured with the GPU timer from 2.0. Without them, town and trainstation_02 are expected at 40-55 fps (GPU) and coast below 40.
- **Hybrid option** (3D unchanged from today, text and HUD sharper): display buffers at 960x544, 3D view rendered at 640x368 into an RT and scaled up with one blit, vgui and captions drawn at native resolution. This fixes the root of the tiny captions (IMPROVE-ENTRYPOINTS.md root map) for ~3 MB of extra display memory and a 960x544 blit per frame. Where: `game/client/viewrender.cpp` (view render target and rect), `launcher_vita/main.cpp` (display size separate from render size). Medium effort.

## 4. vitaGL build options and GXM features worth trying

| Option | Effect | Verdict |
|---|---|---|
| `vglSetupRenderTargetScenesNum(n, 1)` | display render target sized for n scenes per frame | try first (2.2), launcher only |
| `STORE_DEPTH_STENCIL=1` (current) | load and store depth on every scene | replace with a policy (2.3) |
| `DEPTH_STENCIL_HACK=1` | no depth memory at all | no: breaks resumed scenes and partial renders |
| `vglUseLowPrecision` / `fastprecision` | fp16 math | lossy, experiment only, separate cache path |
| Per-variable precision in the vitaGL translator (map `mediump` to `half` instead of stripping, `glsl_utils.c:1349`) | lets ToGL mark color-only temporaries and the sRGB suffix as half | fork feature, medium effort, near-lossless if limited to color math |
| `SHARK_OPT_UNSAFE` (Ofast) | more aggressive compiler | try with a separate cache path; check visuals |
| `NO_DEBUG=1`, `*_SPEEDHACK` | CPU-side only | outside this GPU ledger (IMPROVE-ENTRYPOINTS.md entry 2) |
| `vglUseVramForUSSE` / cached pools | shader code in VRAM | tested, no gain (IMPROVE-ENTRYPOINTS.md A/B) |
| Shader patcher cache | patched programs are cached per blend state already; patcher pools 1 MB each, 24/23 KB used (`vp_ts1.log`) | no action |
| `sceGxmColorSurfaceSetGammaMode` | hardware sRGB encode | investigate (2.4b) |
| `sceGxmBeginScene` validRegion (vitaGL passes NULL, `gxm.c:718-723`) | limit tile work to the written region (e.g. a 640x368 copy into 1024x1024) | small win for `_rt_PowerOfTwoFB` copies; fork patch |
| `sceGxmColorSurfaceSetDitherMode` | dithering on RGBA8 output | not a perf item |
| Memory type for render targets | already CDRAM (`gpu_utils.c:116-118`) | no action |

## 5. Next steps in order
1. Add the scene counter and the GPU timer (2.0); log the msaa argument.
2. Run the `-vita_nodiscard` diagnostic on vbench (trainstation_02), vb_town, vb_c17 and vb_coast to size 2.1.
3. Launcher `vglSetupRenderTargetScenesNum(4,1)` A/B (2.2).
4. Implement 2.1 properly; then the vitaGL fork patches 2.3(a)/(b), kept local.
5. Re-run 960x544 on the same benches; decide between native, hybrid or 720x408.

## Status 2026-11-01 (implemented, not yet on hardware)
- 2.1 done on `vita-mt` (commit 269e4fd7, ToGL only): the translator writes a marker instead of the discard; every pixel shader compiles without it; the discard variant is built from the same text at compile time (kept LZSS-compressed), compiled at the shader's first alpha-tested draw, and linked through bit 0 of the pair cache's extra key (alpha test on). Pairs are re-selected when alpha test toggles. Untested on hardware. Known costs: every pixel shader's text changes, so vitaGL's shader cache recompiles each once; a cold variant compile can stall an alpha-tested material's first draw (preloading variants via PREPARE SHADERS/glshaders.cfg is a follow-up).
- 2.0 done: vitaGL fork commit 8128043 (`vglGetSceneStats`: scenes begun on display and FBOs, time in sceGxmBeginScene) and a `gpu:` line in the -vitadebug log every 10 s (`vita-mt-test`): scenes per frame, BeginScene ms/frame, GPU drain after swap (glFinish every 64th frame).
- Packages: `vita-logs/2026-10-30-night/gpu_a.vpk` (instrumentation, no fix), `gpu_b.vpk` (with the fix). Script: `gputests.sh` (warm-up runs for gpu_b's shader cache, then alternating A/B on vbench, vb_town, vb_c17, vb_coast, vb_ts2 at 640x368 and 960x544, with screenshots; ~70 min; restores test21 and the user's files).

## 2.1 measured on hardware (2026-11-02, gpu_a = without, gpu_b = with; 2 alternating runs each, -vitadebug)
| Scene | 640x368 turn fps | 960x544 turn fps | GPU drain 640 / 960 (ms) |
|---|---|---|---|
| d1_trainstation_02 vbench spot | 90.8 -> 133.1 (+47%) | 47.5 -> 73.0 (+54%) | 21.0 -> 13.2 / 41.7 -> 26.5 |
| d1_town_01 | 91.5 -> 112.7 (+23%) | 49.5 -> 77.0 (+56%) | 18.7 -> 5.4 / 38.0 -> 22.9 |
| d3_c17_07 | 116.0 -> 142.6 (+23%) | 63.1 -> 92.2 (+46%) | 14.8 -> 5.9 / 31.9 -> 19.9 |
| d2_coast_03 | 60.2 -> 70.2 (+17%) | 36.5 -> 55.7 (+53%) | 15.1 -> 5.6 / 51.6 -> 23.5 |
| d1_trainstation_02 plaza (vb_ts2, CPU-bound) | 39.2 -> 41.0 (+5%) | 27.6 -> 38.5 (+39%) | 19.3 -> 8.8 / 75.6 -> 27.8 |
Screenshots: identical (0-18 px) or within run-to-run noise in every scene, except town at 960, where the view sits a few pixels apart between builds (each build matches itself; frame-rate dependent simulation, same textures and lighting). No variant compile failures, no faults. Scenes per frame: 1 display + 3 FBO (5.5-5.7 in trainstation_02); sceGxmBeginScene ~0.08 ms/frame, so 2.2 (scenes per frame) is not a cost here.
The ledger's hypothesis holds: the always-on discard was the main GPU cost. At 960x544 every scene measured is now at or above ~38 fps, the plaza (CPU-bound at 640) included.

## 2.1 blocker found 2026-11-02 (shacc fatal internal error)

- PREPARE with the variant caching (play build 6e1c3c92, PR branch cee59f89) broke after ~240 compiles: one discard-free pixel shader (lightmappedgeneric_ps20b, envmap + fog) gives SceShaccCg "fatal internal error on line -1", and every compile after it in the process fails (1153 plain + 557 variant). The UI still says "0 failed, all prepared" (GL compile failures aren't counted: pre-existing).
- Reproduced in isolation with a probe app (scratchpad shacc_probe/, runs as SRCV00001 temporarily). Same text with the discard compiles; without it (also without sRGB, alpha_ref, marker) it crashes. Alpha-only tweaks (uniform branch, max, clamp, +0) don't help. shark_end + shark_init after the failure hangs.
- Trigger needs the full body with only r0 live: truncations with all registers live pass; the r0-only truncation fails only with the last statement `r0.w = pc[12].y * r0.w + r1.w;` (nested lerp-shaped chains into the output alpha). Minimizer state (shacc_probe/mini_state.json, mini.py resumes): lines 25,26,29,30,32,34,36,37 not needed so far; 27 lines left to test.
- Next: finish minimization, try SHARK_OPT levels / fastmath off for the plain shader, then a translator-side workaround; rerun PREPARE cold as the full-set test.
- In play, the same shader compiled cold would break shader compiling for the session: the PR must not be filed and the play build isn't safe for a cold-cache playtest until fixed.
- Resolved 2026-11-02: on-device option sweep on the failing shader: O3/O4 + fastmath crash; O2 + fastmath, O3 without fastmath, O3 + fastprecision compile. Discard-free pixel shaders now compile at -O2 (a428f65d, squashed into PR commit 98b3de4c). Cold PREPARE at 960x544: 5193 materials, 1568 shaders, 0 fatal, 0 compile failures, 0 variant failures, 968 s; vitaGL compiler memory +9.6 MB (baseline cold run 2026-10-27: +11 MB), so restart-after-PREPARE behaves as upstream. Open: the 2.1 fps table was measured with -O3 plain shaders; -O2 perf not yet A/B'd. Pre-existing: PREPARE's "failed" count ignores GL compile failures; vitaGL release_shader leaks s->log of a failed shader.
- O3 vs O2 A/B (2026-11-02, 960x544, 2 runs each, turn fps): trainstation 73.0/72.0, town 77.1/75.7, c17 92.2/90.4, coast 55.7/55.0, plaza 39.0/38.6. -O2 costs 1-2%; GPU drain ~+0.5-1 ms. O3 without fastmath untested (also avoids the crash).
- O3 without fastmath (2026-11-02, test build ab/o3nf): "faster" (town 91 vs 76 fps) but renders wrong: black sky, HUD, crosshair and viewmodel missing (coast idle shot: 110k pixels differ from O2, while each build repeats itself exactly). Rejected; -O2 with fastmath stays.
- Filed 2026-11-02 as LargeVegetable/source-engine#30 (single commit 69dfd9fa: discard variant, PREPARE warming, -O2 workaround, review fixes).

## Anticitizen One dust (d3_c17_02 wall crash), 2026-11-02/03
- env_ar2explosion dust: about 200 particles, about 70 screens of overdraw a frame at 960x544 (counter in prof build). Baseline 380 ms/frame (2.6 fps); r_drawparticles 0: 60 fps; 640x368: 163 ms; -vitanodepthblend: 190 ms; 25% particles: 134 ms; mat_reduceparticles: no drop.
- Done (vita-mt, vita-play): dust ages in real time (80ec7f47: slow stretch 30 -> 20 s); specialized vertexlit_and_unlit_generic pixel shaders, c12 flags + sRGB baked in (031d36cf: dust 380 -> 247 ms, ordinary play +10-60%); PREPARE stamp 3.
- Half resolution dust pass (922162f8 + view id fix + context fix 4826fdc9; vitaGL 7f85dbc vglBlitPremultiplied): deferred AR2 dust drawn into a half-size FBO with occlusion against the scene depth (vglTexImageDepthBuffer, DF32M on unit 15), composited premultiplied. Until 4826fdc9 it never ran: GLMgr::GetCurrentContext returns the SDL context, not the GLMContext. Untested on hardware since the fix; unknowns: depth convention (oT6.z/w vs DF32M) and orientation of the occlusion read.
- GPU per-scene profiler (vitaGL vglProfileFrame, prof launcher logs "gpu frame:" one frame in 64): normal frame = opaque 960x544 ~10 ms, 512x512 depth copy 1.6, translucent 960x544 4-8, display 2.5; in the dust the translucent scene takes 50-196 ms.
- Idle frames with monitors in view: 14 scenes (6 extra 512x512 copy + 960x544 pairs, ~2.6 ms each): UpdateRefractTexture per refracting material? Worth a look.
- Next: hardware run of prof_gpu.vpk (half res pass live), then GXP instruction counts (needs Vita3K source for the header layout).
- 2026-11-06: half res dust works and looks right (user confirmed the mirroring gone). Occlusion: gl_FragCoord.z vs the scene depth (DF32M on unit 15) read at gl_FragCoord.xy / buffer size (vita-mt bdd90924). Worst 10 s window at 960x544: baseline 250 ms (4.0 fps) -> 102 ms (9.8 fps), bad stretch one window (~10 s); no occlusion read was 57 ms (17.4 fps), so the depth read costs about half. Next candidate: half-res depth downsample once per frame. The cause of the mirroring (oT6.xy wrong per sprite) is inferred from the fix, not measured. vdb 0.9.20 tools used: inject + gxmstats, gpu GROUP (raw), frametime, snapshot; capture script vita-logs/2026-10-30-night/dustgo.sh.
- 2026-11-06 scripted dust bench (no walking): vita-logs/2026-10-30-night/dustauto.sh TAG VPK "cmdline" "console cmds": loads half-life-004, noclip to -5560 -5560 120, ent_fire CrushingWall_smoke1_01..03 Explode, windows pre/d1..d4, screenshots. Same spot idles at 26 ms. d1 results (prof_var.vpk, branch prof/play): half res two reads 102 ms; -vitadustlean 3 (hand shader, one depth read does occlusion + soft fade, exact sRGB) 80; lean 2 (sRGB curve on sqrt) 74-79; lean2 div3 56; lean2 div4 49; lean2 scale .5 55; scale .33 46 (wispy, visibly changes the look); div3 scale .7 46; div4 scale .7 44. No blocky edges at div4 at 3x zoom. Candidate: lean 2 + div 4. Lean, div and opacity-compensated scale are test switches on prof/play only so far, not on vita-mt.
- 2026-11-06 final: real code on vita-mt 52102ee7 / vita-play ec5646f0, vitaGL fork 96358ff (all local, nothing pushed, no PRs): lean dust shader, buffer at viewport/4, 2 blur pairs, PREPARE stamp 4. Scripted d1 at the bench spot with the same settings on prof_var: 47 ms (scene alone 26). User playtesting off-session. Play build has no -vitabench; the tested numbers are from prof_var, same settings.
- 2026-11-09 full resolution dust cost breakdown (prof3 -vitapartx, branch prof3, scripted bench, vita_halfres_particles 0, d1 worst window, scene idle ~25 ms): stock 191 ms; no sRGB write 155; stock with the depth read (sampler10, _rt_PowerOfTwoFB alpha) replaced by a constant 153; texture x vertex color only 57; constant color 37. So over idle: raster + blend floor ~12, texture ~20, depth read ~38, sRGB suffix ~36, the rest of the math (screen position divide, water fog divide that c12 makes dead but the compiler can't see, feather, fog) ~60. No single bug: the cost is spread over the shader, times ~70 screens of overdraw. Shader text: vita-logs/2026-10-30-night/partx_shader.txt. Rocket trails use the same materials (g_Mat_DustPuff: particle_smokegrenade, particle_noisesphere with $depthblend), puffs every 4 units, sizes 8 -> 32, ~1 s.
- 2026-11-10 smoke pair (branch vita-smoke off vita-play: ea102be8-ish smoke shaders, viewmodel mask, vita_smoke switch; prof build prof5.vpk): translucent vertex alpha sRGB sprites with a known body (noisesphere, hash 5678b73b) get a vertex+pixel pair with sRGB, screen position, sprite depth and fog argument per vertex, texture read without sRGB decode. Wall crash d1 188 -> 88 ms, d2 129 -> 34 (full res). Same paused frame smoke on vs off: max 3/255 on 0.01% of pixels; 102-111 ms vs 222 ms. Plaza screen (d3_c17_03, monitor_explosion_2/3, +map, setpos -2300 -2200 80, plazaauto.sh): d1 stock 210, smoke 99, smoke + quarter res pass 46. RPG (rocketauto.sh, open street): 35.7 -> 30.9 ms worst window, trail off screen fast. Viewmodel mask: no measurable cost or gain with the pistol. smokegrenade (no $depthblend) never reached the smoke key: not covered yet. Octagon trimming not done (16 quad writers, 8-9% lossless).
