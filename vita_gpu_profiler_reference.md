# Vita GPU Diagnostic & Performance Profiler Reference

Temporary, zero-overhead-when-removed profiling recipes for `PCSX_AwO` (`plugins/gpu_vita_ctr/`).

This document keeps **two separate profiler modes** instead of one combined profiler because their capture strategies are fundamentally opposite:

| Mode | Output CSV | Capture Strategy | Best For |
| :--- | :--- | :--- | :--- |
| **Mode 1: 3D Performance & Overdraw Profiler** | `ux0:data/pcsx-awo/gt2_profile.csv` | **180-frame rolling ring buffer** dumped once around the worst frame-time/overdraw spike (~90 frames before + ~90 frames after), zero disk I/O during gameplay. | 3D frame drops, semi-transparent overdraw (smoke/particles), P4/P8 cache thrashing, CPU vs GPU thread split (`gp0_us`, `vram_sync_us`, `submit_us`, `cpu_emu_us`). |
| **Mode 2: 2D / VRAM / Display-Mode Diagnostic Logger** | `ux0:data/pcsx-awo/vram_diag.csv` | **600-row state-transition + periodic (every 20th frame) logger** spanning 60–150+ seconds, flushed at milestones and on game close. | 2D/UI/FMV visual glitches, interlaced scanline streaming, `disp`/`draw`/`scr` rect mismatches, `rgb24`/`vram_scan` transitions, `CopyGuestVRAM`/`MoveImage`/readback storms, `s_mainTargetValid` preservation. |

> [!TIP]
> Remember to remove temporary profiler instrumentation before final release commits and keep diagnostic CSVs ignored in `.gitignore` (`/gt2_profile.csv`, `/*_diag.csv`).

---

## Mode 1: 3D Performance & Overdraw Ring-Buffer Profiler

Records a 180-frame ring buffer in RAM (~20 KB) and flushes `ux0:data/pcsx-awo/gt2_profile.csv` once after detecting a spike, plus a `# WORST_FRAME` top-6 blended splits table.

### CSV Columns
- **Backend timings (µs):** `interval_us`, `begin_us`, `prep_us`, `trim_us`, `draw_us`, `end_us`
- **Main-thread timings (µs):** `main_us`, `gp0_us`, `vram_sync_us`, `submit_us` (`cpu_emu_us = main_us - gp0_us - vram_sync_us - submit_us`)
- **Geometry & blend breakdown:** `splits`, `verts`, `b_draws`, `b_verts`, `b_cached`, `b_fallback`, `b_discard`, `b_nodiscard`, `b_p0`, `b_p2`, `b_p3`, `b_tf4`, `b_tf8`, `b_tf16`, `b_untex`
- **Blended pixel area (PS1 logical px):** `area_avg`, `area_add`, `area_sub`, `area_qtr`
- **Cache/VRAM counters & state:** `p4_up`, `p8_up`, `vram_up`, `res_scale`, `stencil`

### 1.1 `plugins/gpu_vita_ctr/native_renderer.c`

Add 3 static counters under `#ifdef __vita__`:
```c
global_variable u32 s_profP4Uploads = 0;
global_variable u32 s_profP8Uploads = 0;
global_variable u32 s_profVramUpdates = 0;
```

Increment them at the start of:
- `NativeRenderer_UpdateP4Buffer(...)` -> `s_profP4Uploads++;`
- `NativeRenderer_UpdateP8Buffer(...)` -> `s_profP8Uploads++;`
- `NativeRenderer_UpdateVRAM()` (under `#ifdef __vita__`) -> `s_profVramUpdates++;`

Export getters after `VitaCtrNativeRenderer_SetResolutionScale`:
```c
#ifdef __vita__
int VitaCtrNativeRenderer_GetResolutionScale(void)
{
    return s_resolutionScalePercent;
}

int VitaCtrNativeRenderer_GetStencilEverUsed(void)
{
    return s_stencilEverUsed;
}

void VitaCtrNativeRenderer_ConsumeProfileCounters(u32 *p4Uploads, u32 *p8Uploads, u32 *vramUpdates)
{
    if (p4Uploads) *p4Uploads = s_profP4Uploads;
    if (p8Uploads) *p8Uploads = s_profP8Uploads;
    if (vramUpdates) *vramUpdates = s_profVramUpdates;
    s_profP4Uploads = 0;
    s_profP8Uploads = 0;
    s_profVramUpdates = 0;
}
#endif
```

### 1.2 `plugins/gpu_vita_ctr/gpulib_if.c`

Include `<psp2/kernel/processmgr.h>` and declare:
```c
#ifdef __vita__
extern void VitaCtrNativeGpu_ProfSetMainTimings(u32 mainIntervalUs, u32 gp0Us, u32 vramSyncUs, u32 submitUs);
static SceUInt64 s_profMainPrevPresent = 0;
static u32 s_profMainGp0Us = 0;
static u32 s_profMainVramSyncUs = 0;
#endif
```

Wrap:
- `vram_task_sync(...)` and `flush_pending_guest_copies()` -> accumulate elapsed µs into `s_profMainVramSyncUs`.
- `renderer_do_cmd_list(...)` -> accumulate elapsed µs into `s_profMainGp0Us`.
- `renderer_present_frame(...)` around `NativeGpu_SubmitFrontendFrame()`:
  ```c
  #ifdef __vita__
      const SceUInt64 profSubT0 = sceKernelGetProcessTimeWide();
      NativeGpu_SubmitFrontendFrame();
      const SceUInt64 profSubT1 = sceKernelGetProcessTimeWide();
      const u32 mainIntervalUs = s_profMainPrevPresent != 0
          ? (u32)(profSubT1 - s_profMainPrevPresent) : 0;
      s_profMainPrevPresent = profSubT1;
      VitaCtrNativeGpu_ProfSetMainTimings(mainIntervalUs, s_profMainGp0Us,
          s_profMainVramSyncUs, (u32)(profSubT1 - profSubT0));
      s_profMainGp0Us = 0;
      s_profMainVramSyncUs = 0;
  #else
      NativeGpu_SubmitFrontendFrame();
  #endif
  ```

### 1.3 `plugins/gpu_vita_ctr/native_gpu.c`

Include `<psp2/kernel/processmgr.h>` under `#ifdef __vita__` and declare the 3 `native_renderer.c` getters:
```c
int VitaCtrNativeRenderer_GetResolutionScale(void);
int VitaCtrNativeRenderer_GetStencilEverUsed(void);
void VitaCtrNativeRenderer_ConsumeProfileCounters(u32 *p4Uploads, u32 *p8Uploads, u32 *vramUpdates);
```

Hook points in `native_gpu.c`:
1. `NativeGpu_BackendThreadMain`: call `NativeGpu_ProfBeginFrame()` before `Platform_BeginScene()`, time `Platform_BeginScene()` / `NativeGpu_DrawPreparedFrame()` / `Platform_EndScene()`, and call `NativeGpu_ProfFinishFrame(t0, t1, t2, t3, packet->blankDisplay || packet->dispEnv.isrgb24)`.
2. `NativeGpu_SetSplitShaderState`: save `s_profLastCachedP4 = cachedP4;`.
3. `NativeGpu_DrawSplitRangePass` (when `blendMode != BM_NONE`) & `NativeGpu_FlushBlendBatch` (on `stateAlreadyBound`): call `NativeGpu_ProfRecordBlendDraw(...)` which computes exact 2D triangle area via `|ax*by - ay*bx| >> 1` and tracks the top-6 heaviest blend splits.
4. `NativeGpu_DrawPreparedFrame`: time `prepUs` (classify + coalesce + build depth batches + upload VBO) and `drawUs` (draw submission), and record `totalSplits` / `totalVerts`.
5. Trigger condition in `NativeGpu_ProfFinishFrame`:
   - `isRaceSpike = (intervalUs >= 40000u && totalVerts >= 4000u)`
   - `isSmokeSpike = (intervalUs >= 35000u && totalBlendArea >= 40000ull)` (2 consecutive frames)
   - Records 90 post-spike frames and dumps `PCSX_AWO_APP_ROOT "/gt2_profile.csv"` whenever the new capture beats `s_profBestDumpedArea` or `s_profBestDumpedInterval + 2000`.

---

## Mode 2: 2D / VRAM / Display-Mode Diagnostic Logger

Long-horizon state-transition logger (`600` rows in RAM, ~60 KB) that captures display/draw mode changes, interlaced CPU→VRAM upload storms, FMV/RGB24 transitions, and render-target preservation across long intros/menus (60–150+ seconds) without inner-loop overhead.

### CSV Columns
- **Timings (µs):** `frame`, `interval_us`, `begin_us`, `draw_us`, `end_us`
- **Display & draw environments:** `disp_x/y/w/h`, `scr_x/y/w/h`, `rgb24`, `blank`, `draw_x/y/w/h`, `isbg`, `vram_scan`
- **Split & texture summary:** `splits`, `verts`, `tf4`, `tf8`, `tf16`, `untex`, `c_p4`, `c_p8`, `fb_fbk`, `offscr`, `s0` (`fmt:page:clut:blend:clipWxclipH`)
- **VRAM transfer & cache counters:** `copy_cnt`, `copy_px`, `last_copy` (`x:y:wxh`), `move_cnt`, `move_gpu`, `vram_up`, `vram_rects`, `p4_up`, `p8_up`, `readbacks`
- **Main render-target state:** `m_val` (`s_mainTargetValid`), `m_pres` (`s_mainTargetPreservedThisFrame`), `m_mod` (`s_mainTargetModifiedThisFrame`)

### 2.1 `plugins/gpu_vita_ctr/native_renderer.c`

Add static counters under `#ifdef __vita__`:
```c
global_variable u32 s_diagCopyCnt = 0;
global_variable u32 s_diagCopyPx = 0;
global_variable s16 s_diagLastCopyX = 0, s_diagLastCopyY = 0, s_diagLastCopyW = 0, s_diagLastCopyH = 0;
global_variable u32 s_diagMoveCnt = 0;
global_variable u32 s_diagMoveGpuCnt = 0;
global_variable u32 s_diagVramUpCnt = 0;
global_variable u32 s_diagVramUpRects = 0;
global_variable u32 s_diagP4UpCnt = 0;
global_variable u32 s_diagP8UpCnt = 0;
global_variable u32 s_diagReadbackCnt = 0;
```

Increment them at:
- `VitaCtrNativeRenderer_CopyGuestVRAM(...)`: `s_diagCopyCnt++; s_diagCopyPx += (u32)(w * h);` and save `x, y, w, h`.
- `VitaCtrNativeRenderer_MoveVRAM(...)`: `s_diagMoveCnt++;` and `s_diagMoveGpuCnt++;` on GPU fast-path hit.
- `NativeRenderer_UpdateVRAM()` (under `#ifdef __vita__`): `s_diagVramUpCnt++; s_diagVramUpRects += (u32)rectCount;`.
- `NativeRenderer_UpdateP4Buffer(...)` / `NativeRenderer_UpdateP8Buffer(...)`: `s_diagP4UpCnt++;` / `s_diagP8UpCnt++;`.
- `NativeRenderer_SyncGpuVRAMToCPU(...)` (when `needsReadback` is true): `s_diagReadbackCnt++;`.

Export `VitaCtrNativeRenderer_ConsumeDiagCounters(...)` to read & reset all counters plus `s_mainTargetValid`, `s_mainTargetPreservedThisFrame`, and `s_mainTargetModifiedThisFrame`.

### 2.2 `plugins/gpu_vita_ctr/native_gpu.c`

1. Include `../../frontend/vita/paths.h` under `#ifdef __vita__`, define `VITA_DIAG_MAX_ROWS 600` + `VitaDiagRow`, and add `bool diagFbFeedback;` to `GPUDrawSplit` (set from `framebufferFeedback` in `AddSplit`).
2. Track per-frame `s_diagCurCachedP4`, `s_diagCurCachedP8`, and `s_diagCurOffscr` in `NativeGpu_SetSplitShaderState`.
3. In `NativeGpu_BackendThreadMain`:
   - Time `Platform_BeginScene()`, `NativeGpu_DrawPreparedFrame()`, and `Platform_EndScene()`.
   - Log a row whenever:
     - `fno <= 20`, **or**
     - any display/draw/mode state changed (`disp`, `scr`, `draw`, `rgb24`, `blank`, `vram_scan`, `splits`, or `(copyCnt == 0)` toggled), **or**
     - `(fno % 20) == 0`, **or**
     - `intervalUs > 22000`, `moveCnt > 0`, or `readbackCnt > 0`.
   - Flush `PCSX_AWO_APP_ROOT "/vram_diag.csv"` at row counts `60, 150, 300, 450, 600` **and** inside `NativeGpu_ShutdownBackend()` (when closing the game via Pause Menu → Close Game).
   - **Note:** Periodic disk flushes on `ux0:` add a brief ~60–160 ms hitch on the flush frame itself; when measuring pure frame pacing, flush only on `NativeGpu_ShutdownBackend()`.
