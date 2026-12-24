/* PlayStation Vita hardware GPU backend for PCSX-ReARMed. The native renderer is derived from REDRIVER2/PsyCross MIT code through CTR Native / the PSXRecomp Vita integration. Keep the corresponding third-party notices when redistributing this backend. */

#include <SDL3/SDL.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <vitaGL.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <macros.h>
#include <platform.h>
#include "platform/native_gpu.h"
#include "platform/native_gpu_links.h"
#include "platform/native_renderer.h"

#ifdef force_inline
#undef force_inline
#endif
#include "../gpulib/gpu.h"
#include "../gpulib/gpu_timing.h"
#include "../../frontend/plugin_lib.h"
#include "../../frontend/vita/paths.h"

extern int neon_renderer_init(void);
extern void neon_renderer_finish(void);
extern int neon_renderer_do_cmd_list(uint32_t *list, int count, uint32_t *ex_regs,
    int *cycles_sum, int *cycles_last, int *last_cmd);
extern void neon_renderer_sync_ecmds(uint32_t *ecmds);
extern void neon_renderer_update_caches(int x, int y, int w, int h, int state_changed);
extern void neon_renderer_flush_queues(void);
extern void neon_renderer_set_interlace(int enable, int is_odd);
extern void neon_renderer_set_config(const struct rearmed_cbs *cbs);
extern void neon_renderer_notify_screen_change(const struct psx_gpu_screen *screen);

static int s_neon_selected;
static int s_game_renderer = -1;
int VitaGpu_UsingNeon(void) { return s_neon_selected; }

SDL_Window *g_window;
int gNativeAntiAliasingEnabled;
int gNativeDitheringEnabled = 1;
int g_dbg_emulatorPaused;
int g_dbg_polygonSelected = -1;

static int s_context_ready;
static int s_frame_started;
static uint16_t *s_guest_vram;

#define VITA_RGB24_REGION_SLOTS 4

typedef struct VitaCtrRgb24UploadRegion {
    int valid;
    int consumed;
    int x0;
    int y0;
    int x1;
    int y1;
} VitaCtrRgb24UploadRegion;

static VitaCtrRgb24UploadRegion s_rgb24_upload_regions[VITA_RGB24_REGION_SLOTS];

void Platform_Log(const char *fmt, ...);

extern int ParseTaglessPrimitive(u32 *command);
extern void VitaCtrNativeGpu_SetDisplayEnv(int x, int y, int w, int h, int screen_x, int screen_y, int screen_w, int screen_h, int depth24, int rgb24_source_byte_offset);
extern void VitaCtrNativeRenderer_SetPresentationAspect(int width, int height);
extern void VitaCtrNativeRenderer_SetAspectMode(int mode);
extern void VitaCtrNativeRenderer_SetResolutionScale(int percent);
extern void VitaCtrNativeRenderer_SetDynamicResolution(int enabled);
extern const char *VitaSettings_GetOption(const char *key);
extern int VitaCtrNativeRenderer_CopyGuestVRAM(const u16 *src, int x, int y, int w, int h);
extern void VitaCtrNativeRenderer_MoveVRAM(int sx, int sy, int dx, int dy, int w, int h, int setMsb);
extern void VitaCtrNativeRenderer_MarkMainCpuVRAM(int x, int y, int w, int h);
extern void VitaCtrNativeRenderer_ApplyMainCpuVRAM(void);
extern void VitaCtrNativeRenderer_ApplyMainCpuVRAMDraw(void);
extern void VitaCtrNativeRenderer_DiscardMainCpuVRAM(void);
extern void VitaCtrNativeRenderer_ReadGuestVRAM(u16 *dst, int x, int y, int w, int h);
extern void NativeGpu_SetFrontendDisplayBlank(int blank);
extern int NativeGpu_GetRenderDisplayBlank(void);
extern void VitaCtrNativeGpu_SetFrontendVBlankCount(u32 vblankCount);
extern u32 VitaCtrNativeGpu_GetRenderVBlankCount(void);
extern int NativeGpu_FrameUsesVRAMScanout(void);
extern void NativeGpu_ForceSynchronousFrame(void);
extern void NativeRenderer_PresentBlank(void);
extern void NativeRenderer_FinishPostProcessingFrame(void);
#ifdef __vita__
#include "../../frontend/vita/frame_interpolation.h"
#endif

void Platform_Log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
}

void Platform_LogError(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void Platform_LogWarn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void Platform_LogFlush(void)
{
    fflush(stdout);
    fflush(stderr);
}

void Platform_PollHostEvents(void) {}

int NativeAdhoc_IsDialogRunning(void)
{
    return 0;
}

b32 NativeGhostInput_GetReplayOverlayState(u32 *buttonsHeld, u8 *stickLX,
    u8 *stickLY, u8 *stickRX, u8 *stickRY)
{
    (void)buttonsHeld;
    (void)stickLX;
    (void)stickLY;
    (void)stickRX;
    (void)stickRY;
    return 0;
}

int NativeGpuLinks_IsRegisteredHostPointer(const void *hostPtr)
{
    (void)hostPtr;
    return 0;
}

int NativeGpuLinks_IsRegisteredHostRange(const void *hostPtr, size_t size)
{
    (void)hostPtr;
    (void)size;
    return 0;
}

int Platform_BeginScene(void)
{
    NativeRenderer_BeginScene();
    return 1;
}

void Platform_EndScene(void)
{
    const DISPENV *display = NativeGpu_GetRenderDispEnv();
    const DRAWENV *draw = NativeGpu_GetRenderDrawEnv();
    const int blank = NativeGpu_GetRenderDisplayBlank();
    const int use_vram_scanout = NativeGpu_FrameUsesVRAMScanout();
#ifdef __vita__
    if (!s_neon_selected && !blank)
        VitaFrameInterp_BeginFrame(VitaCtrNativeGpu_GetRenderVBlankCount());
#endif
    if (!display->isrgb24 && !use_vram_scanout) {
        // CPU-only PS1 frames have no primitive batch, so draw-page uploads must also be applied here.
        VitaCtrNativeRenderer_ApplyMainCpuVRAMDraw();
        VitaCtrNativeRenderer_ApplyMainCpuVRAM();
    }
    else
        VitaCtrNativeRenderer_DiscardMainCpuVRAM();
    NativeRenderer_EndScene();
    if (blank) {
        if (!display->isrgb24 && !use_vram_scanout)
            NativeRenderer_StoreFrameBuffer(draw->clip.x, draw->clip.y, draw->clip.w, draw->clip.h);
        NativeRenderer_PresentBlank();
    }
    else if (display->isrgb24 || use_vram_scanout) {
        NativeRenderer_PresentVRAMDisplay();
    }
    else {
        NativeRenderer_StoreFrameBuffer(draw->clip.x, draw->clip.y, draw->clip.w, draw->clip.h);
        NativeRenderer_PresentMainRenderTarget();
    }
    NativeRenderer_SwapWindow();
}

void VitaCtrNativeRenderer_PresentCurrentFrame(void)
{
    const DISPENV *display = NativeGpu_GetRenderDispEnv();
    const int blank = NativeGpu_GetRenderDisplayBlank();

    if (blank)
        NativeRenderer_PresentBlank();
    else if (display->isrgb24)
        NativeRenderer_PresentVRAMDisplay();
    else
        NativeRenderer_PresentMainRenderTarget();
    NativeRenderer_FinishPostProcessingFrame();
}

typedef struct VitaNeonCpuPresentTask {
    const void *pixels;
    int width;
    int height;
    int pitch;
    int result;
} VitaNeonCpuPresentTask;

extern int NativeRenderer_PresentNeonCpuFrame(const void *pixels, int width, int height, int pitch);

static void VitaGpu_PresentNeonCpuFrameTask(void *arg)
{
    VitaNeonCpuPresentTask *task = (VitaNeonCpuPresentTask *)arg;
    task->result = NativeRenderer_PresentNeonCpuFrame(task->pixels, task->width, task->height, task->pitch);
}

int VitaGpu_PresentNeonFrame(const void *pixels, int width, int height, int pitch)
{
    VitaNeonCpuPresentTask task;
    if (!s_context_ready || !s_neon_selected || !pixels)
        return 0;
    task.pixels = pixels;
    task.width = width;
    task.height = height;
    task.pitch = pitch;
    task.result = 0;
    NativeGpu_RunBackendTaskSync(VitaGpu_PresentNeonCpuFrameTask, &task);
    return task.result;
}

typedef struct VitaCtrVramTask {
    uint16_t *pixels;
    int x, y, w, h;
    int dst_x, dst_y;
    uint8_t r, g, b;
} VitaCtrVramTask;

static void backend_clear(void *arg)
{
    VitaCtrVramTask *task = (VitaCtrVramTask *)arg;
    NativeRenderer_EndScene();
    NativeRenderer_ClearVRAM(task->x, task->y, task->w, task->h,
        task->r, task->g, task->b);
}

static void backend_copy(void *arg)
{
    VitaCtrVramTask *task = (VitaCtrVramTask *)arg;
    NativeRenderer_EndScene();
    NativeRenderer_CopyVRAM(task->pixels, task->x, task->y, task->w, task->h,
        task->dst_x, task->dst_y);
}

static void backend_read(void *arg)
{
    VitaCtrVramTask *task = (VitaCtrVramTask *)arg;
    NativeRenderer_EndScene();
    NativeRenderer_ReadVRAM(task->pixels, task->x, task->y, task->w, task->h);
}

#define VITA_PENDING_GUEST_COPY_CAP 256
typedef struct VitaPendingGuestCopy {
    int16_t x, y, w, h;
    uint8_t is_rgb24;
} VitaPendingGuestCopy;

typedef struct VitaCtrGuestCopyBatch {
    const VitaPendingGuestCopy *items;
    int count;
} VitaCtrGuestCopyBatch;

static VitaPendingGuestCopy s_pending_guest_copies[VITA_PENDING_GUEST_COPY_CAP];
static int s_pending_guest_copy_count = 0;

static void backend_copy_guest_batch(void *arg)
{
    const VitaCtrGuestCopyBatch *batch = (const VitaCtrGuestCopyBatch *)arg;
    const int disp_rgb24 = NativeGpu_GetRenderDispEnv()->isrgb24;
    NativeRenderer_EndScene();
    for (int i = 0; i < batch->count; ++i) {
        const VitaPendingGuestCopy *it = &batch->items[i];
        if (VitaCtrNativeRenderer_CopyGuestVRAM(s_guest_vram,
                it->x, it->y, it->w, it->h) &&
            !it->is_rgb24 && !disp_rgb24)
            VitaCtrNativeRenderer_MarkMainCpuVRAM(it->x, it->y, it->w, it->h);
    }
}

static void flush_pending_guest_copies(void)
{
    if (s_pending_guest_copy_count <= 0)
        return;
    VitaCtrGuestCopyBatch batch;
    batch.items = s_pending_guest_copies;
    batch.count = s_pending_guest_copy_count;
    s_pending_guest_copy_count = 0;
    NativeGpu_RunBackendTaskSync(backend_copy_guest_batch, &batch);
}

static void backend_move_vram(void *arg)
{
    VitaCtrVramTask *task = (VitaCtrVramTask *)arg;
    NativeRenderer_EndScene();
    VitaCtrNativeRenderer_MoveVRAM(task->x, task->y,
        task->dst_x, task->dst_y, task->w, task->h, task->r != 0);
    if (!NativeGpu_GetRenderDispEnv()->isrgb24)
        VitaCtrNativeRenderer_MarkMainCpuVRAM(task->dst_x, task->dst_y, task->w, task->h);
}

static void backend_read_guest(void *arg)
{
    VitaCtrVramTask *task = (VitaCtrVramTask *)arg;
    NativeRenderer_EndScene();
    VitaCtrNativeRenderer_ReadGuestVRAM(s_guest_vram,
        task->x, task->y, task->w, task->h);
}

static void vram_task_sync(NativeGpuBackendTaskFn callback, VitaCtrVramTask *task)
{
    flush_pending_guest_copies();
    if (NativeGpu_HasPendingSplits()) {
        NativeGpu_ForceSynchronousFrame();
        NativeGpu_FlushFrontendSplitsSync();
    }
    NativeGpu_RunBackendTaskSync(callback, task);
}

int ClearImage(RECT16 *rect, uint8_t r, uint8_t g, uint8_t b)
{
    VitaCtrVramTask task;
    if (!rect)
        return 0;
    memset(&task, 0, sizeof(task));
    task.x = rect->x;
    task.y = rect->y;
    task.w = rect->w;
    task.h = rect->h;
    task.r = r;
    task.g = g;
    task.b = b;
    vram_task_sync(backend_clear, &task);
    return 0;
}

int LoadImage(RECT16 *rect, void *p)
{
    VitaCtrVramTask task;
    if (!rect || !p)
        return 0;
    memset(&task, 0, sizeof(task));
    task.pixels = (uint16_t *)p;
    task.w = rect->w;
    task.h = rect->h;
    task.dst_x = rect->x;
    task.dst_y = rect->y;
    vram_task_sync(backend_copy, &task);
    return 0;
}

int MoveImage(RECT16 *rect, int x, int y)
{
    VitaCtrVramTask task;
    if (!rect)
        return 0;
    memset(&task, 0, sizeof(task));
    task.x = rect->x;
    task.y = rect->y;
    task.w = rect->w;
    task.h = rect->h;
    task.dst_x = x;
    task.dst_y = y;
    vram_task_sync(backend_move_vram, &task);
    return 0;
}

int StoreImage(RECT16 *rect, uint32_t *p)
{
    VitaCtrVramTask task;
    if (!rect || !p)
        return 0;
    memset(&task, 0, sizeof(task));
    task.pixels = (uint16_t *)p;
    task.x = rect->x;
    task.y = rect->y;
    task.w = rect->w;
    task.h = rect->h;
    vram_task_sync(backend_read, &task);
    return 0;
}

static inline uint32_t normalize_gp0_xy(uint32_t word)
{
    if ((word & 0xf800f800u) == 0)
        return word;
    const int32_t x = (int32_t)((word & 0x7ffu) ^ 0x400u) - 0x400;
    const int32_t y = (int32_t)(((word >> 16) & 0x7ffu) ^ 0x400u) - 0x400;
    return (uint16_t)x | ((uint32_t)(uint16_t)y << 16);
}

static void normalize_gp0_coordinates(uint32_t *words, int count)
{
    const unsigned command = words[0] >> 24;
    if ((command & 0xe0) == 0x20) {
        const int vertices = (command & 8) ? 4 : 3;
        const int stride = 1 + ((command >> 2) & 1) + ((command >> 4) & 1);
        for (int i = 0, offset = 1; i < vertices && offset < count; i++, offset += stride)
            words[offset] = normalize_gp0_xy(words[offset]);
    } else if ((command & 0xe0) == 0x40) {
        const int stride = (command & 16) ? 2 : 1;
        for (int offset = 1; offset < count; offset += stride) {
            if ((command & 8) && (words[offset] & 0xf000f000u) == 0x50005000u)
                break;
            words[offset] = normalize_gp0_xy(words[offset]);
        }
    } else if ((command & 0xe0) == 0x60 && count > 1) {
        words[1] = normalize_gp0_xy(words[1]);
    }
}

static void submit_gp0_packet(const uint32_t *words, int count)
{
    if (!s_context_ready || !words || count <= 0 || count > 255)
        return;

    const uint32_t w0 = words[0];
    if (w0 == 0)
        return;

    if (s_pending_guest_copy_count > 0)
        flush_pending_guest_copies();

    const unsigned command = w0 >> 24;

    /* Fast path: DrawEnv (0xE0..0xEF) and FillRect (0x02) never touch the P_TAG
     * header or mutate payload words, and do not sign-extend coordinates. */
    if ((command & 0xf0u) == 0xe0u || command == 0x02u) {
        ParseTaglessPrimitive((u32 *)words);
        return;
    }

    /* Fast path for polygons (0x20..0x3F): zero-copy when all vertex XY values
     * are already normalized (bits 15:11 clear), otherwise tiny 13-word copy. */
    if ((command & 0xe0u) == 0x20u && count <= 12) {
        const int vertices = (command & 8u) ? 4 : 3;
        const int stride = 1 + (int)((command >> 2) & 1u) + (int)((command >> 4) & 1u);
        uint32_t dirty = 0;
        for (int i = 0, offset = 1; i < vertices && offset < count; i++, offset += stride)
            dirty |= words[offset];
        if ((dirty & 0xf800f800u) == 0) {
            ParseTaglessPrimitive((u32 *)words);
            return;
        }
        uint32_t small[13];
        small[0] = ((uint32_t)count << 24) | 0x00ffffffu;
        for (int i = 0; i < count; i++)
            small[i + 1] = words[i];
        for (int i = 0, offset = 1; i < vertices && offset < count; i++, offset += stride)
            small[offset + 1] = normalize_gp0_xy(small[offset + 1]);
        ParseTaglessPrimitive((u32 *)(small + 1));
        return;
    }

    /* Fast path for sprites/tiles (0x60..0x7F): zero-copy when XY is clean. */
    if ((command & 0xe0u) == 0x60u && count <= 4) {
        if (count <= 1 || (words[1] & 0xf800f800u) == 0) {
            ParseTaglessPrimitive((u32 *)words);
            return;
        }
        uint32_t small[5];
        small[0] = ((uint32_t)count << 24) | 0x00ffffffu;
        for (int i = 0; i < count; i++)
            small[i + 1] = words[i];
        small[2] = normalize_gp0_xy(small[2]);
        ParseTaglessPrimitive((u32 *)(small + 1));
        return;
    }

    uint32_t packet[257];
    packet[0] = ((uint32_t)count << 24) | 0x00ffffffu;
    memcpy(packet + 1, words, (size_t)count * sizeof(uint32_t));
    /* GP0 ignores coordinate bits 15:11. Normalize only geometry here;
     * VRAM transfer positions, dimensions, colors and UVs retain their ABI. */
    normalize_gp0_coordinates(packet + 1, count);
    ParseTaglessPrimitive((u32 *)(packet + 1));
}

typedef struct RendererInitTask {
    int result;
} RendererInitTask;

static void backend_renderer_init(void *arg)
{
    RendererInitTask *task = (RendererInitTask *)arg;
    task->result = 0;

    if (!NativeRenderer_InitialiseRender((char *)"PCSX AwO", 960, 544, 0))
        return;
    if (!NativeRenderer_InitialisePSX())
        return;

    const char *aspect = VitaSettings_GetOption("vita_aspect_ratio");
    int aspect_mode = 0;
    if (aspect && strcmp(aspect, "16:9_stretched") == 0)
        aspect_mode = 1;
    else if (aspect && strcmp(aspect, "16:9_unstretched") == 0)
        aspect_mode = 2;
    VitaCtrNativeRenderer_SetAspectMode(aspect_mode);
    const char *res_scale = VitaSettings_GetOption("vita_resolution_scale");
    int scale_percent = 100;
    if (res_scale && strcmp(res_scale, "75") == 0)
        scale_percent = 75;
    else if (res_scale && strcmp(res_scale, "67") == 0)
        scale_percent = 67;
    else if (res_scale && strcmp(res_scale, "50") == 0)
        scale_percent = 50;
    VitaCtrNativeRenderer_SetResolutionScale(scale_percent);
    const char *dyn_res = VitaSettings_GetOption("vita_dynamic_resolution");
    VitaCtrNativeRenderer_SetDynamicResolution(dyn_res && strcmp(dyn_res, "enabled") == 0);
    VitaCtrNativeRenderer_CopyGuestVRAM(s_guest_vram, 0, 0, 1024, 512);
    NativeRenderer_UpdateVRAM();
    task->result = 1;
}

static void backend_renderer_shutdown(void *arg)
{
    (void)arg;
    NativeRenderer_Shutdown();
}

static int init_context(void)
{
    RendererInitTask task;

    if (s_context_ready)
        return 1;
    if (!s_guest_vram)
        return 0;

    sceIoMkdir(PCSX_AWO_APP_ROOT, 0777);
    sceIoMkdir(PCSX_AWO_SHADER_CACHE_DIR, 0777);

    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        SysPrintf("PCSX AwO: SDL video init failed: %s\n", SDL_GetError());
        return 0;
    }
    if (!NativeGpu_InitBackend(960, 544)) {
        SysPrintf("PCSX AwO: High Octane GPU thread init failed\n");
        return 0;
    }

    memset(&task, 0, sizeof(task));
    NativeGpu_RunBackendTaskSync(backend_renderer_init, &task);
    if (!task.result) {
        SysPrintf("PCSX AwO: High Octane renderer init failed\n");
        NativeGpu_ShutdownBackend();
        return 0;
    }

    VitaCtrNativeGpu_SetDisplayEnv(0, 0, 320, 240, 0, 0, 320, 240, 0, 0);
    NativeGpu_BeginFrontendFrame();
    s_frame_started = 1;
    s_context_ready = 1;
    SysPrintf("PCSX AwO: GPU = CTR High Octane native, 4:3 725x544 target\n");
    return 1;
}

static int command_words(const uint32_t *list, int count, int *cmd_out)
{
    int cmd;
    int len;
    int n;

    if (count <= 0)
        return 0;
    cmd = (int)(LE32TOH(list[0]) >> 24);
    *cmd_out = cmd;
    len = 1 + cmd_lengths[cmd];
    if (len > count)
        return 0;

    if (cmd >= 0x48 && cmd <= 0x4f) {
        for (n = 2; ; n++) {
            if (n + 1 >= count)
                return 0;
            if ((LE32TOH(list[n + 1]) & 0xf000f000u) == 0x50005000u)
                break;
        }
        len += n - 2;
    }
    else if (cmd >= 0x58 && cmd <= 0x5f) {
        for (n = 2; ; n++) {
            if (n * 2 >= count)
                return 0;
            if ((LE32TOH(list[n * 2]) & 0xf000f000u) == 0x50005000u)
                break;
        }
        len += (n - 2) * 2;
    }
    return len;
}

static void account_timing(const uint32_t *list, int cmd,
    uint32_t *cycle_sum, uint32_t *cycle_last)
{
    const int16_t *slist = (const int16_t *)list;
    int w, h;

    switch (cmd) {
    case 0x02:
        w = ((LE16TOH(slist[4]) & 0x3ff) + 0xf) & ~0xf;
        h = LE16TOH(slist[5]) & 0x1ff;
        gput_sum(*cycle_sum, *cycle_last, gput_fill(w, h));
        break;
    case 0x20 ... 0x23: gput_sum(*cycle_sum, *cycle_last, gput_poly_base()); break;
    case 0x24 ... 0x27: gput_sum(*cycle_sum, *cycle_last, gput_poly_base_t()); break;
    case 0x28 ... 0x2b: gput_sum(*cycle_sum, *cycle_last, gput_quad_base()); break;
    case 0x2c ... 0x2f: gput_sum(*cycle_sum, *cycle_last, gput_quad_base_t()); break;
    case 0x30 ... 0x33: gput_sum(*cycle_sum, *cycle_last, gput_poly_base_g()); break;
    case 0x34 ... 0x37: gput_sum(*cycle_sum, *cycle_last, gput_poly_base_gt()); break;
    case 0x38 ... 0x3b: gput_sum(*cycle_sum, *cycle_last, gput_quad_base_g()); break;
    case 0x3c ... 0x3f: gput_sum(*cycle_sum, *cycle_last, gput_quad_base_gt()); break;
    case 0x40 ... 0x4f:
    case 0x50 ... 0x5f:
        gput_sum(*cycle_sum, *cycle_last, gput_line(0));
        break;
    case 0x60 ... 0x63:
        w = LE16TOH(slist[4]) & 0x3ff;
        h = LE16TOH(slist[5]) & 0x1ff;
        gput_sum(*cycle_sum, *cycle_last, gput_sprite(w, h));
        break;
    case 0x64 ... 0x67:
        w = LE16TOH(slist[6]) & 0x3ff;
        h = LE16TOH(slist[7]) & 0x1ff;
        gput_sum(*cycle_sum, *cycle_last, gput_sprite(w, h));
        break;
    case 0x68 ... 0x6b:
        gput_sum(*cycle_sum, *cycle_last, gput_sprite(1, 1));
        break;
    case 0x70 ... 0x77:
        gput_sum(*cycle_sum, *cycle_last, gput_sprite(8, 8));
        break;
    case 0x78 ... 0x7f:
        gput_sum(*cycle_sum, *cycle_last, gput_sprite(16, 16));
        break;
    default:
        break;
    }
}

int renderer_do_cmd_list(uint32_t *list, int count, uint32_t *ex_regs,
    int *cycles_sum, int *cycles_last, int *last_cmd)
{
    if (s_neon_selected)
        return neon_renderer_do_cmd_list(list, count, ex_regs, cycles_sum, cycles_last, last_cmd);
    uint32_t cyc_sum = 0;
    uint32_t cyc = (uint32_t)*cycles_last;
    int pos = 0;
    int cmd = 0;

    while (pos < count) {
        int len = command_words(list + pos, count - pos, &cmd);
        uint32_t *packet = list + pos;

        if (len <= 0) {
            cmd = -1;
            break;
        }
        if (cmd >= 0x80 && cmd <= 0xdf)
            break;

        account_timing(packet, cmd, &cyc_sum, &cyc);

        if (cmd >= 0x24 && cmd <= 0x3f && (cmd & 4)) {
            const int tpage_index = 4 + ((cmd >> 4) & 1);
            ex_regs[1] = (ex_regs[1] & ~0x1ffu) |
                ((LE32TOH(packet[tpage_index]) >> 16) & 0x1ffu);
        }
        if (cmd >= 0xe0 && cmd <= 0xe7)
            ex_regs[cmd & 7] = LE32TOH(packet[0]);

        submit_gp0_packet(packet, len);
        pos += len;
    }

    *cycles_sum += (int)cyc_sum;
    *cycles_last = (int)cyc;
    *last_cmd = cmd;
    return pos;
}

int renderer_init(void)
{
    /* gpulib maps VRAM later from GPUrearmedCallbacks(). Keep GPUinit cheap and create the vitaGL backend once gpu.vram is available. */
    s_guest_vram = gpu.vram;
    return 0;
}

void renderer_finish(void)
{
    if (s_neon_selected)
        neon_renderer_finish();
    s_neon_selected = 0;
    s_game_renderer = -1;
    if (!s_context_ready)
        return;

    s_pending_guest_copy_count = 0;
    NativeGpu_SyncBackend();
    NativeGpu_RunBackendTaskSync(backend_renderer_shutdown, NULL);
    NativeGpu_ShutdownBackend();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    s_context_ready = 0;
    s_frame_started = 0;
    s_guest_vram = NULL;
}

void renderer_sync_ecmds(uint32_t *ecmds)
{
    if (s_neon_selected) {
        neon_renderer_sync_ecmds(ecmds);
        return;
    }
    int i;
    if (!s_context_ready || !ecmds)
        return;
    for (i = 1; i <= 6; i++)
        submit_gp0_packet(&ecmds[i], 1);
}

void renderer_update_caches(int x, int y, int w, int h, int state_changed)
{
    if (s_neon_selected) {
        neon_renderer_update_caches(x, y, w, h, state_changed);
        return;
    }
    (void)state_changed;
    if (!s_context_ready || !s_guest_vram || w <= 0 || h <= 0)
        return;

    if (gpu.status & PSX_GPU_STATUS_RGB24) {
        const int x1 = x + w;
        const int y1 = y + h;
        const int max_w = ((gpu.screen.hres > 0 ? gpu.screen.hres : 320) * 3 + 1) / 2;
        const int max_h = gpu.screen.vres > 0 ? gpu.screen.vres : 240;
        int match = -1;

        for (int i = 0; i < VITA_RGB24_REGION_SLOTS; ++i) {
            VitaCtrRgb24UploadRegion *r = &s_rgb24_upload_regions[i];
            if (!r->valid || r->consumed)
                continue;
            if (x <= r->x1 && x1 >= r->x0 && y <= r->y1 && y1 >= r->y0) {
                const int nx0 = x < r->x0 ? x : r->x0;
                const int ny0 = y < r->y0 ? y : r->y0;
                const int nx1 = x1 > r->x1 ? x1 : r->x1;
                const int ny1 = y1 > r->y1 ? y1 : r->y1;
                if (nx1 - nx0 <= max_w && ny1 - ny0 <= max_h) {
                    match = i;
                    break;
                }
            }
        }
        if (match < 0) {
            for (int i = 0; i < VITA_RGB24_REGION_SLOTS; ++i) {
                VitaCtrRgb24UploadRegion *r = &s_rgb24_upload_regions[i];
                if (r->valid && r->consumed && x >= r->x0 && x1 <= r->x1 && y >= r->y0 && y1 <= r->y1) {
                    match = i;
                    memset(r, 0, sizeof(*r));
                    break;
                }
            }
        }
        if (match < 0) {
            for (int i = 0; i < VITA_RGB24_REGION_SLOTS; ++i) {
                if (!s_rgb24_upload_regions[i].valid || s_rgb24_upload_regions[i].consumed) {
                    match = i;
                    memset(&s_rgb24_upload_regions[i], 0, sizeof(s_rgb24_upload_regions[i]));
                    break;
                }
            }
        }
        if (match < 0) {
            match = 0;
            memset(&s_rgb24_upload_regions[0], 0, sizeof(s_rgb24_upload_regions[0]));
        }

        VitaCtrRgb24UploadRegion *region = &s_rgb24_upload_regions[match];
        if (!region->valid) {
            region->valid = 1;
            region->x0 = x;
            region->y0 = y;
            region->x1 = x1;
            region->y1 = y1;
        }
        else {
            if (x < region->x0) region->x0 = x;
            if (y < region->y0) region->y0 = y;
            if (x1 > region->x1) region->x1 = x1;
            if (y1 > region->y1) region->y1 = y1;
        }
    }

    if (NativeGpu_HasPendingSplits()) {
        flush_pending_guest_copies();
        NativeGpu_ForceSynchronousFrame();
        NativeGpu_FlushFrontendSplitsSync();
    }

    const uint8_t is_rgb24 = (gpu.status & PSX_GPU_STATUS_RGB24) ? 1 : 0;
    if (s_pending_guest_copy_count > 0) {
        VitaPendingGuestCopy *prev = &s_pending_guest_copies[s_pending_guest_copy_count - 1];
        if (prev->is_rgb24 == is_rgb24 && prev->x == x && prev->w == w &&
            y >= prev->y && y <= prev->y + prev->h) {
            const int end_y = y + h > prev->y + prev->h ? y + h : prev->y + prev->h;
            prev->h = (int16_t)(end_y - prev->y);
            return;
        }
    }
    if (s_pending_guest_copy_count >= VITA_PENDING_GUEST_COPY_CAP)
        flush_pending_guest_copies();
    {
        VitaPendingGuestCopy *slot = &s_pending_guest_copies[s_pending_guest_copy_count++];
        slot->x = (int16_t)x;
        slot->y = (int16_t)y;
        slot->w = (int16_t)w;
        slot->h = (int16_t)h;
        slot->is_rgb24 = is_rgb24;
    }
}

void renderer_flush_queues(void)
{
    if (s_neon_selected)
        neon_renderer_flush_queues();
    /* Submission happens at vout_update. Keeping this non-blocking preserves the renderer thread overlap that CTR Native relies on. */
}

void renderer_barrier(void)
{
    if (s_neon_selected) {
        neon_renderer_flush_queues();
        return;
    }
    if (!s_context_ready)
        return;
    flush_pending_guest_copies();
    if (NativeGpu_HasPendingSplits()) {
        NativeGpu_ForceSynchronousFrame();
        NativeGpu_FlushFrontendSplitsSync();
    }
    NativeGpu_SyncBackend();
}

void renderer_sync_vram_to_cpu(int x, int y, int w, int h)
{
    if (s_neon_selected) {
        neon_renderer_flush_queues();
        return;
    }
    VitaCtrVramTask task;
    if (!s_context_ready || !s_guest_vram || w <= 0 || h <= 0)
        return;

    renderer_barrier();
    memset(&task, 0, sizeof(task));
    task.x = x;
    task.y = y;
    task.w = w;
    task.h = h;
    NativeGpu_RunBackendTaskSync(backend_read_guest, &task);
}

int renderer_move_vram(int sx, int sy, int dx, int dy, int w, int h, int set_msb)
{
    VitaCtrVramTask task;
    if (s_neon_selected || !s_context_ready)
        return 0;
    if (w <= 0 || h <= 0)
        return 1;

    memset(&task, 0, sizeof(task));
    task.x = sx;
    task.y = sy;
    task.dst_x = dx;
    task.dst_y = dy;
    task.w = w;
    task.h = h;
    task.r = set_msb ? 1 : 0;
    vram_task_sync(backend_move_vram, &task);
    return 1;
}

void renderer_set_interlace(int enable, int is_odd)
{
    if (s_neon_selected) {
        neon_renderer_set_interlace(enable, is_odd);
        return;
    }
    (void)enable;
    (void)is_odd;
}

void renderer_set_config(const struct rearmed_cbs *cbs)
{
    s_guest_vram = gpu.vram;
    if (!s_context_ready && !init_context()) {
        SysPrintf("PCSX AwO: deferred High Octane renderer init failed\n");
        return;
    }
    if (s_game_renderer < 0) {
        const char *chosen = VitaSettings_GetOption("vita_renderer");
        s_game_renderer = chosen && strcmp(chosen, "neon") == 0 ? 1 : 0;
    }
    if (s_game_renderer == 1) {
        if (!s_neon_selected) {
            if (neon_renderer_init() < 0) {
                SysPrintf("PCSX AwO: NEON renderer init failed\n");
                return;
            }
            s_neon_selected = 1;
            neon_renderer_sync_ecmds(gpu.ex_regs);
        }
        neon_renderer_set_config(cbs);
        SysPrintf("PCSX AwO: GPU = ReARMed NEON software\n");
        return;
    }
    if (cbs->pl_set_gpu_caps)
        cbs->pl_set_gpu_caps(GPU_CAP_OWNS_DISPLAY);
    gNativeDitheringEnabled = cbs->dithering != 0;
}

void renderer_notify_screen_change(const struct psx_gpu_screen *screen)
{
    if (s_neon_selected)
        neon_renderer_notify_screen_change(screen);
    (void)screen;
}

int renderer_present_frame(struct psx_gpu *psx_gpu, int src_x, int src_y, int src_byte_offset, int x, int y, int w, int h)
{
    int display_width;
    int display_height;
    const int rgb24 = !!(psx_gpu->status & PSX_GPU_STATUS_RGB24);

    if (!s_context_ready)
        return 0;

    flush_pending_guest_copies();

    display_width = psx_gpu->screen.hres > 0 ? psx_gpu->screen.hres : w;
    display_height = psx_gpu->state.screen_centering_type == C_BORDERLESS ? h :
        (psx_gpu->screen.vres > 0 ? psx_gpu->screen.vres : h);
    if (display_width <= 0 || display_height <= 0 || w <= 0 || h <= 0)
        return 0;

    if (rgb24) {
        const int source_byte_x = src_byte_offset & 2047;
        const int source_y = (src_byte_offset >> 11) & 511;
        int best = -1;
        int best_area = 0;

        for (int i = 0; i < VITA_RGB24_REGION_SLOTS; ++i) {
            VitaCtrRgb24UploadRegion *region = &s_rgb24_upload_regions[i];
            if (!region->valid)
                continue;
            const int region_byte_x0 = region->x0 * 2;
            const int region_byte_x1 = region->x1 * 2;
            const int byte_x = region_byte_x0 - source_byte_x;
            const int byte_w = region_byte_x1 - region_byte_x0;
            const int active_x = byte_x / 3;
            const int active_w = byte_w / 3;
            const int active_y = region->y0 - source_y;
            const int active_h = region->y1 - region->y0;

            if (byte_x >= 0 && byte_w > 0 &&
                (byte_x % 3) == 0 && (byte_w % 3) == 0 &&
                active_x >= 0 && active_y >= 0 &&
                active_w >= (display_width * 3) / 4 &&
                active_x + active_w <= display_width &&
                active_y + active_h <= display_height) {
                const int area = active_w * active_h;
                if (area > best_area) {
                    best_area = area;
                    best = i;
                }
            }
        }

        if (best >= 0) {
            VitaCtrRgb24UploadRegion *region = &s_rgb24_upload_regions[best];
            const int region_byte_x0 = region->x0 * 2;
            const int region_byte_x1 = region->x1 * 2;
            const int byte_x = region_byte_x0 - source_byte_x;
            const int byte_w = region_byte_x1 - region_byte_x0;
            const int active_x = byte_x / 3;
            const int active_w = byte_w / 3;
            const int active_y = region->y0 - source_y;
            const int active_h = region->y1 - region->y0;
            x += active_x;
            y += active_y;
            w = active_w;
            h = active_h;
            src_byte_offset = (src_byte_offset +
                active_y * 2048 + active_x * 3) & 0xfffff;
            region->consumed = 1;
        }
    }
    else {
        memset(s_rgb24_upload_regions, 0, sizeof(s_rgb24_upload_regions));
    }

    if (!s_frame_started) {
        NativeGpu_BeginFrontendFrame();
        s_frame_started = 1;
    }
    VitaCtrNativeGpu_SetDisplayEnv(src_x, src_y, display_width, display_height,
        x, y, w, h, rgb24, src_byte_offset);
    VitaCtrNativeGpu_SetFrontendVBlankCount(*psx_gpu->state.frame_count);
    NativeGpu_SetFrontendDisplayBlank(0);
    NativeGpu_SubmitFrontendFrame();
    NativeGpu_BeginFrontendFrame();
    s_frame_started = 1;
    return 1;
}

void renderer_present_blank(void)
{
    if (!s_context_ready)
        return;

    flush_pending_guest_copies();

    if (!s_frame_started) {
        NativeGpu_BeginFrontendFrame();
        s_frame_started = 1;
    }
    NativeGpu_SetFrontendDisplayBlank(1);
    NativeGpu_SubmitFrontendFrame();
    NativeGpu_BeginFrontendFrame();
    s_frame_started = 1;
}
