# Vita GPU & Main-Thread Ring-Buffer Profiler (Reference)

Lightweight, zero-I/O-during-gameplay profiler for `PCSX_AwO` (`plugins/gpu_vita_ctr/`).
Records a 180-frame ring buffer in RAM (~20 KB) and flushes `ux0:data/pcsx-awo/gt2_profile.csv` once after detecting a spike (capturing ~90 frames before + ~90 frames during/after), plus a `# WORST_FRAME` top-6 blended splits table.

## CSV Columns

- **Backend timings (µs):** `interval_us`, `begin_us`, `prep_us`, `trim_us`, `draw_us`, `end_us`
- **Main-thread timings (µs):** `main_us`, `gp0_us`, `vram_sync_us`, `submit_us` (`cpu_emu_us = main_us - gp0_us - vram_sync_us - submit_us`)
- **Geometry & blend breakdown:** `splits`, `verts`, `b_draws`, `b_verts`, `b_cached`, `b_fallback`, `b_discard`, `b_nodiscard`, `b_p0`, `b_p2`, `b_p3`, `b_tf4`, `b_tf8`, `b_tf16`, `b_untex`
- **Blended pixel area (PS1 logical px):** `area_avg`, `area_add`, `area_sub`, `area_qtr`
- **Cache/VRAM counters & state:** `p4_up`, `p8_up`, `vram_up`, `res_scale`, `stencil`

---

## 1. `plugins/gpu_vita_ctr/native_renderer.c`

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

---

## 2. `plugins/gpu_vita_ctr/gpulib_if.c`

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
- `vram_task_sync(...)` -> accumulate elapsed µs into `s_profMainVramSyncUs`.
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

---

## 3. `plugins/gpu_vita_ctr/native_gpu.c`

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
