// gfx_gpu.c — the SDL_GPU backend of the gfx seam: the device, the swapchain or an offscreen screen, frames,
// render targets and passes, the upload ring and the readback (docs/sdl_gpu_port.md phase 1; gfx_gpu.h, gfx.h).
// Metal on macOS (MSL), Vulkan on Linux and Windows (SPIR-V), D3D12 on Windows (DXBC); the shaders come from gfx_shader.c.
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE   // (glibc's dladdr and Dl_info, ring_report)
#endif
#ifdef SM_GPU
#include "gfx.h"
#include "drawlog.h"
#include "gfx_backend.h"
#include "gfx_gpu.h"
#include "gfx_pipeline.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <dlfcn.h>
#else
#define COBJMACROS
#include <d3d12.h>
#include <d3d12sdklayers.h>
#endif

// Metal has no 24-bit depth (docs/sdl_gpu_spike.md Q1): the screen's and every target's depth is D32F.
#define GPU_DEPTH_FORMAT SDL_GPU_TEXTUREFORMAT_D32_FLOAT
#define UPLOAD_DEFAULT_MB 16
#define UPLOAD_MAX_CMDS 1024
#define UPLOAD_ALIGN 256u   // (Metal wants 4; Vulkan the texel block size; D3D12 512 for textures, which SDL pads itself)

// A render target. w, h first (gfx.c reads them).
struct GfxTarget {
    u32 w, h;
    GfxFormat fmt;
    SDL_GPUTexture *col, *dep;
};

typedef struct UpCmd {
    SDL_GPUTexture *tex;   // a texture upload (region), else a buffer upload
    SDL_GPUBuffer *buf;
    SDL_GPUTextureRegion reg;
    u32 src_off, dst_off, size;
} UpCmd;

// A submit's fence shared by its users (an upload slot, readbacks): the last one to let go releases it.
typedef struct FenceRef {
    SDL_GPUFence *f;
    int refs;
} FenceRef;

struct GfxReadback {
    SDL_GPUTransferBuffer *tb;
    u32 size;
    FenceRef *fence;      // the submit that carries the copy (after queued is cleared)
    bool queued;          // the copy is recorded in the open command buffer, not yet submitted
    bool busy;            // started and not yet taken
    struct GfxReadback *next;   // the device's list of queued ones
};

typedef struct UpSlot {
    SDL_GPUTransferBuffer *tb;
    u8 *map;
    u32 cap, used;
    UpCmd *cmds;
    u32 ncmd;
    bool in_cb;          // copies from this slot were recorded in the open command buffer: it needs that submit's fence
    FenceRef *fence;     // the last submit that read this slot
} UpSlot;

#define STREAM_CHUNKS 8   // the vertex ring's most chunks per slot (8 MB each by default: $SM_GFX_STREAM_MB)

typedef struct GpuDevice {
    GfxDevice base;   // (first: gfx.c finds the ops table through it)
    SDL_Window *win;
    SDL_GPUDevice *dev;
    bool live;        // the window is claimed (not a headless run)
    bool vsync, gpu_sync, limiter;
    SDL_GPUTextureFormat swap_fmt;
    GfxTarget screen;   // col: this frame's swapchain image (live) or the offscreen target's
    GfxTarget off;      // headless: owns its textures
    bool offscreen;
    SDL_GPUTexture *live_dep;
    u32 live_dep_w, live_dep_h;
    SDL_GPUCommandBuffer *cb;
    SDL_GPURenderPass *rp;
    bool in_frame, screen_cleared, screen_depth_cleared;
    f32 clear[4];
    u64 swap_ns, sync_ns, acquire_ns;
    UpSlot up[GFX_GPU_UPLOAD_SLOTS];
    u32 slot, up_cap;
    SDL_GPUTransferBuffer *dl;   // readback staging, grown on demand
    u32 dl_cap;
    char driver[48];
    bool warned_limiter, warned_live_read, warned_frame_read;
    // the open pass as asked for (a stream write or an upload sync ends it and begins it again)
    GfxPassDesc cur_pd;
    bool cur_screen;
    SDL_GPUTextureFormat cur_color, cur_depth;
    // the streaming vertex ring: per upload slot, chunks of stream_cap bytes (a GPU buffer each, bump-allocated, with its own staging buffer
    // kept mapped): what was written is copied by a command buffer of its own just before the frame's is submitted (stream_commit), so a
    // write never splits a pass. A frame that outgrows a chunk goes on in the slot's next one (made the first time it is needed, kept):
    // nothing is skipped below STREAM_CHUNKS chunks
    struct { struct { SDL_GPUBuffer *buf; SDL_GPUTransferBuffer *tb; u8 *map; u32 used, staged; } ch[STREAM_CHUNKS]; u32 cur; bool warned; } stream[GFX_GPU_UPLOAD_SLOTS];
    u32 stream_cap;
    GfxPipelineCache *pc;
    struct { SDL_GPUSampler *s; } smp[8];
    struct GfxReadback *rb_queued;   // readbacks recorded in the open command buffer
    u32 pass_serial;                 // phase 4: counts passes begun (state set on a pass is lost with it)
    struct { GfxPassDesc pd; bool had; } pstack[2];   // phase 4: gfx_gpu_pass_push
    u32 npstack;
    // gfx_gpu_screen_capture_*: the screen's frame drawn into these instead (the match-end freeze, app/victoryfx.c)
    SDL_GPUTexture *cap_col, *cap_dep, *cap_saved_col, *cap_saved_dep;
    u32 cap_w, cap_h;
    SDL_GPUTextureFormat cap_fmt;
    bool cap_on, cap_have, cap_saved_cleared, cap_saved_dcleared;
} GpuDevice;

static GpuDevice *g_gpu;       // the one device (gfx_clear has no device argument)
static bool g_headless;        // gfx_headless_hints ran: no window is claimed, frames go offscreen

static GpuDevice *DEV(GfxDevice *g) { return (GpuDevice *)g; }

// ---- a lost device (gfx_gpu.h) -----------------------------------------------------------------------------------------------

static SDL_AtomicInt g_lost;
static char g_lost_why[320];

static bool lost_error(const char *e)
{
    // DXGI_ERROR_DEVICE_REMOVED / HUNG / RESET / DRIVER_INTERNAL_ERROR (SDL's D3D12 driver writes "(0x887A0006)", the removed reason
    // in place of REMOVED), and Vulkan's VK_ERROR_DEVICE_LOST
    static const char *const codes[] = { "887A0005", "887A0006", "887A0007", "887A0020", "VK_ERROR_DEVICE_LOST" };
    if (!e || !e[0]) return false;
    for (size_t i = 0; i < SDL_arraysize(codes); i++)
        if (SDL_strcasestr(e, codes[i])) return true;
    return false;
}

bool gfx_gpu_note_failure(const char *where)
{
    const char *e = SDL_GetError();
    if (!lost_error(e)) return false;
    if (SDL_CompareAndSwapAtomicInt(&g_lost, 0, 1)) {
        snprintf(g_lost_why, sizeof g_lost_why, "%s: %s", where, e);
        SDL_Log("gfx: THE GPU DEVICE IS LOST (%s). Nothing more is sent to it: no frames, pipelines, shaders or submits", g_lost_why);
    }
    return true;
}

bool gfx_gpu_is_lost(void) { return SDL_GetAtomicInt(&g_lost) != 0; }

// ---- D3D12's debug layer messages (Windows, $SM_GPU_DEBUG on D3D12) -----------------------------------------------------
// SDL logs the debug layer's messages through ID3D12InfoQueue1, which Windows 10's own D3D12 runtime lacks, and makes the layer break
// (an exception: the process dies) on a CORRUPTION message. Here the same device is opened again (D3D12 gives a process one device an
// adapter: the default adapter's is SDL's on a one-GPU machine), its info queue told not to break, and its stored messages logged at
// gfx_gpu_debug_poll (each frame's submit, each pipeline made) with where they were found.
#ifdef _WIN32
static ID3D12InfoQueue *g_iq;
static SDL_Mutex *g_iq_mu;

// The debug layer raises exception 0x87D for a message it wants a debugger to see; with no debugger it is unhandled and ends the process.
// Logged (its parameters: a message's text where one points at one) and continued.
static LONG WINAPI d3d12_debug_veh(EXCEPTION_POINTERS *ep)
{
    const EXCEPTION_RECORD *r = ep->ExceptionRecord;
    if (r->ExceptionCode != 0x87D) return EXCEPTION_CONTINUE_SEARCH;
    static int n;
    if (n++ < 200) {
        fprintf(stderr, "gfx: d3d12 debug: exception 0x87D, %u parameters:", (unsigned)r->NumberParameters);
        for (DWORD i = 0; i < r->NumberParameters && i < 4; i++) fprintf(stderr, " %llx", (unsigned long long)r->ExceptionInformation[i]);
        fprintf(stderr, "\n");
        for (DWORD i = 0; i < r->NumberParameters && i < 4; i++) {
            const char *p = (const char *)r->ExceptionInformation[i];
            if ((uintptr_t)p > 0x10000 && !IsBadReadPtr(p, 8)) fprintf(stderr, "  [%u] %.400s\n", (unsigned)i, p);
        }
        gfx_gpu_debug_poll("an exception 0x87D");
    }
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void d3d12_debug_attach(SDL_GPUDevice *dev)
{
    if (!SDL_getenv("SM_GPU_DEBUG") || SDL_strcmp(SDL_GetGPUDeviceDriver(dev), "direct3d12") != 0) return;
    setvbuf(stdout, NULL, _IONBF, 0);   // (a debugging run that dies keeps every line it logged)
    AddVectoredExceptionHandler(1, d3d12_debug_veh);
    static const IID iid_dev = { 0x189819f1, 0x1db6, 0x4b57, { 0xbe, 0x54, 0x18, 0x21, 0x33, 0x9b, 0x85, 0xf7 } };
    static const IID iid_iq = { 0x0742a90b, 0xc387, 0x483f, { 0xb9, 0x46, 0x30, 0xa7, 0xe4, 0xe6, 0x14, 0x58 } };
    HMODULE m = LoadLibraryA("d3d12.dll");
    PFN_D3D12_CREATE_DEVICE create = m ? (PFN_D3D12_CREATE_DEVICE)(void *)GetProcAddress(m, "D3D12CreateDevice") : NULL;
    ID3D12Device *d = NULL;
    if (!create || FAILED(create(NULL, D3D_FEATURE_LEVEL_11_0, &iid_dev, (void **)&d)) || !d) {
        SDL_Log("gfx: d3d12 debug: no device of our own to read the debug layer from");
        return;
    }
    if (FAILED(ID3D12Device_QueryInterface(d, &iid_iq, (void **)&g_iq))) g_iq = NULL;
    ID3D12Device_Release(d);
    if (!g_iq) {
        SDL_Log("gfx: d3d12 debug: no info queue (the debug layer is off: SM_GPU_DEBUG makes SDL turn it on)");
        return;
    }
    g_iq_mu = SDL_CreateMutex();
    ID3D12InfoQueue_SetBreakOnSeverity(g_iq, D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
    ID3D12InfoQueue_SetBreakOnSeverity(g_iq, D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
    ID3D12InfoQueue_SetMessageCountLimit(g_iq, 4096);
    SDL_Log("gfx: d3d12 debug: reading the debug layer's messages (no break on corruption)");
}

void gfx_gpu_debug_poll(const char *where)
{
    if (!g_iq) return;
    SDL_LockMutex(g_iq_mu);
    const UINT64 n = ID3D12InfoQueue_GetNumStoredMessages(g_iq);
    static u32 logged;
    for (UINT64 i = 0; i < n; i++) {
        SIZE_T len = 0;
        if (FAILED(ID3D12InfoQueue_GetMessage(g_iq, i, NULL, &len)) || !len) continue;
        D3D12_MESSAGE *msg = SDL_malloc(len);
        if (msg && SUCCEEDED(ID3D12InfoQueue_GetMessage(g_iq, i, msg, &len)) && msg->Severity <= D3D12_MESSAGE_SEVERITY_WARNING && logged < 2000) {
            static const char *const sev[] = { "CORRUPTION", "ERROR", "WARNING", "INFO", "MESSAGE" };
            SDL_Log("d3d12 %s #%d (%s): %s", sev[msg->Severity < 5 ? msg->Severity : 4], (int)msg->ID, where, msg->pDescription);
            logged++;
            if (msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR && SDL_getenv("SM_GPU_DEBUG_STOP")) {   // (stop before the GPU runs it)
                SDL_SetError("the D3D12 debug layer's %s #%d, SM_GPU_DEBUG_STOP (taken as 0x887A0005)", sev[msg->Severity], (int)msg->ID);
                gfx_gpu_note_failure(where);
            }
        }
        SDL_free(msg);
    }
    ID3D12InfoQueue_ClearStoredMessages(g_iq);
    SDL_UnlockMutex(g_iq_mu);
}
#else
void gfx_gpu_debug_poll(const char *where) { (void)where; }
#endif

const char *gfx_gpu_lost_why(void) { return gfx_gpu_is_lost() ? g_lost_why : NULL; }

const char *gfx_gpu_renderer_string(GfxDevice *g)
{
    static char buf[256];
    if (!g) return "sdl_gpu";
    if (!buf[0]) {
        SDL_GPUDevice *dev = DEV(g)->dev;
        SDL_PropertiesID pr = SDL_GetGPUDeviceProperties(dev);
        const char *name = SDL_GetStringProperty(pr, SDL_PROP_GPU_DEVICE_NAME_STRING, "?");
        const char *ver = SDL_GetStringProperty(pr, SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING, NULL);
        if (!ver || !ver[0]) ver = SDL_GetStringProperty(pr, SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING, NULL);   // (AMD's Vulkan: no info string)
        if (!ver || !ver[0]) ver = "?";
        snprintf(buf, sizeof buf, "SDL_GPU %s | %s | %s", SDL_GetGPUDeviceDriver(dev), name, ver);
        for (char *p = buf; *p; p++)
            if (*p == '\n' || *p == '\r' || *p == '=') *p = ' ';
    }
    return buf;
}

static SDL_GPUTextureFormat sdl_format(GfxFormat f)
{
    return f == GFX_FMT_RGBA32F ? SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT
           : f == GFX_FMT_RGBA16F ? SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
                                  : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

static size_t format_bpp(GfxFormat f) { return f == GFX_FMT_RGBA32F ? 16 : f == GFX_FMT_RGBA16F ? 8 : 4; }

// ---- accessors (gfx_gpu.h) ---------------------------------------------------------------------------

SDL_GPUDevice *gfx_gpu_device(GfxDevice *g) { return DEV(g)->dev; }
SDL_GPURenderPass *gfx_gpu_pass(GfxDevice *g) { return DEV(g)->rp; }
SDL_GPUTextureFormat gfx_gpu_screen_format(GfxDevice *g) { return DEV(g)->swap_fmt; }
SDL_GPUTextureFormat gfx_gpu_depth_format(void) { return GPU_DEPTH_FORMAT; }
SDL_GPUTextureFormat gfx_gpu_target_format(const GfxTarget *t) { return sdl_format(t->fmt); }
SDL_GPUTexture *gfx_gpu_target_texture(const GfxTarget *t) { return t->col; }
SDL_GPUTexture *gfx_gpu_target_depth(const GfxTarget *t) { return t->dep; }

SDL_GPUCommandBuffer *gfx_gpu_cmdbuf(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->cb && !gfx_gpu_is_lost()) {
        d->cb = SDL_AcquireGPUCommandBuffer(d->dev);
        if (!d->cb && !gfx_gpu_note_failure("acquiring a command buffer")) SDL_Log("gfx: SDL_AcquireGPUCommandBuffer: %s", SDL_GetError());
    }
    return d->cb;
}

// ---- the upload ring ---------------------------------------------------------------------------------

static bool slot_prepare(GpuDevice *d, UpSlot *u)
{
    if (u->tb) return true;
    u->cmds = SDL_calloc(UPLOAD_MAX_CMDS, sizeof *u->cmds);
    SDL_GPUTransferBufferCreateInfo ci = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, d->up_cap, 0 };
    u->tb = SDL_CreateGPUTransferBuffer(d->dev, &ci);
    u->map = u->tb ? SDL_MapGPUTransferBuffer(d->dev, u->tb, false) : NULL;   // (kept mapped for the buffer's life)
    if (!u->cmds || !u->tb || !u->map) {
        SDL_Log("gfx: upload staging buffer (%u MB): %s", d->up_cap >> 20, SDL_GetError());
        return false;
    }
    u->cap = d->up_cap;
    return true;
}

// Reserve `size` bytes (aligned) in this frame's slot and a command; NULL if over budget.
static FenceRef *fr_ref(FenceRef *r)
{
    if (r) r->refs++;
    return r;
}
static void fr_unref(GpuDevice *d, FenceRef *r)
{
    if (r && --r->refs == 0) {
        SDL_ReleaseGPUFence(d->dev, r->f);
        SDL_free(r);
    }
}

static u8 *up_reserve(GpuDevice *d, u32 size, u32 *off, UpCmd **cmd)
{
    UpSlot *u = &d->up[d->slot];
    if (!size || !slot_prepare(d, u)) return NULL;
    u32 a = (u->used + UPLOAD_ALIGN - 1) & ~(UPLOAD_ALIGN - 1);
    if (size > u->cap) {
        SDL_Log("gfx: upload of %u bytes is larger than the %u-byte staging slot ($SM_GFX_UPLOAD_MB); split it", size, u->cap);
        return NULL;
    }
    if (a > u->cap || size > u->cap - a || u->ncmd >= UPLOAD_MAX_CMDS) return NULL;
    *off = a;
    *cmd = &u->cmds[u->ncmd++];
    u->used = a + size;
    return u->map + a;
}

bool gfx_gpu_upload_texture(GfxDevice *g, const SDL_GPUTextureRegion *region, const void *data, size_t size)
{
    GpuDevice *d = DEV(g);
    u32 off;
    UpCmd *c;
    u8 *dst = size <= 0xFFFFFFFFu ? up_reserve(d, (u32)size, &off, &c) : NULL;
    if (!dst) return false;
    memcpy(dst, data, size);
    SDL_zerop(c);
    c->tex = region->texture;
    c->reg = *region;
    c->src_off = off;
    c->size = (u32)size;
    return true;
}

bool gfx_gpu_upload_buffer(GfxDevice *g, SDL_GPUBuffer *buf, u32 dst_offset, const void *data, u32 size)
{
    GpuDevice *d = DEV(g);
    u32 off;
    UpCmd *c;
    u8 *dst = up_reserve(d, size, &off, &c);
    if (!dst) return false;
    memcpy(dst, data, size);
    SDL_zerop(c);
    c->buf = buf;
    c->src_off = off;
    c->dst_off = dst_offset;
    c->size = size;
    return true;
}

u32 gfx_gpu_upload_remaining(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    UpSlot *u = &d->up[d->slot];
    u32 cap = u->tb ? u->cap : d->up_cap, used = (u->used + UPLOAD_ALIGN - 1) & ~(UPLOAD_ALIGN - 1);
    return used >= cap ? 0 : cap - used;
}

void gfx_gpu_upload_forget(GfxDevice *g, const SDL_GPUTexture *tex)
{
    if (!g || !tex) return;
    GpuDevice *d = DEV(g);
    UpSlot *u = &d->up[d->slot];
    u32 n = 0;
    for (u32 i = 0; i < u->ncmd; i++)
        if (u->cmds[i].tex != tex) u->cmds[n++] = u->cmds[i];
    u->ncmd = n;   // (the staging bytes stay reserved until the slot comes round again)
}

void gfx_gpu_upload_flush(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    UpSlot *u = &d->up[d->slot];
    if (!u->ncmd) return;
    if (d->rp) {
        SDL_Log("gfx: gfx_gpu_upload_flush inside a render pass; the copies wait for the next one");
        return;
    }
    SDL_GPUCommandBuffer *cb = gfx_gpu_cmdbuf(g);
    if (!cb) return;
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    for (u32 i = 0; i < u->ncmd; i++) {
        const UpCmd *c = &u->cmds[i];
        if (c->tex) {
            SDL_GPUTextureTransferInfo ti = { u->tb, c->src_off, c->reg.w, c->reg.h };
            SDL_UploadToGPUTexture(cp, &ti, &c->reg, false);
        } else {
            SDL_GPUTransferBufferLocation src = { u->tb, c->src_off };
            SDL_GPUBufferRegion dst = { c->buf, c->dst_off, c->size };
            SDL_UploadToGPUBuffer(cp, &src, &dst, false);
        }
    }
    SDL_EndGPUCopyPass(cp);
    u->ncmd = 0;
    u->in_cb = true;
}

static void submit_cb(GpuDevice *d, bool wait);

// Next frame's slot: flush what the last one queued, then wait until the GPU is done with the slot we move to.
// Who spent the vertex ring this frame, by the writer's call site (docs/sdl_gpu_port.md "Vertex ring"): logged with the ring's warning,
// so an overflow names what filled it, and with $SM_GFX_STREAM_LOG every 300 frames (a budget check). A call site is the return
// address of gfx_gpu_stream_write's caller, named by dladdr where there is one.
#define RING_WRITERS 32
static struct RingBy { const void *at; u32 bytes, calls; } s_ring_by[RING_WRITERS];
static u32 s_ring_frames;

static void ring_note(const void *at, u32 bytes)
{
    for (int i = 0; at && i < RING_WRITERS; i++)
        if (!s_ring_by[i].at || s_ring_by[i].at == at) {
            s_ring_by[i].at = at, s_ring_by[i].bytes += bytes, s_ring_by[i].calls++;
            return;
        }
}

static int ring_by_cmp(const void *a, const void *b)
{
    const u32 x = ((const struct RingBy *)a)->bytes, y = ((const struct RingBy *)b)->bytes;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void ring_report(const char *why, u32 used, u32 cap)
{
    struct RingBy t[RING_WRITERS];
    memcpy(t, s_ring_by, sizeof t);
    qsort(t, RING_WRITERS, sizeof t[0], ring_by_cmp);
    SDL_Log("gfx: stream ring %s: %u of %u bytes; by writer:", why, used, cap);
    for (int i = 0; i < 8 && t[i].at; i++) {
        const char *name = "?";
#if !defined(_WIN32)
        Dl_info di;
        if (dladdr(t[i].at, &di) && di.dli_sname) name = di.dli_sname;
#endif
        SDL_Log("gfx:   %-28s %8u bytes in %u writes", name, t[i].bytes, t[i].calls);
    }
}

static void slot_next(GpuDevice *d)
{
    if (d->stream[d->slot].ch[0].used && ++s_ring_frames % 300 == 0 && SDL_getenv("SM_GFX_STREAM_LOG"))
        ring_report("this frame", d->stream[d->slot].cur * d->stream_cap + d->stream[d->slot].ch[d->stream[d->slot].cur].used, d->stream_cap);
    memset(s_ring_by, 0, sizeof s_ring_by);
    gfx_gpu_upload_flush(&d->base);
    submit_cb(d, false);   // (copies recorded outside a frame must have their fence before the slot changes)
    d->slot = (d->slot + 1) % GFX_GPU_UPLOAD_SLOTS;
    UpSlot *u = &d->up[d->slot];
    if (u->fence) {
        SDL_WaitForGPUFences(d->dev, true, &u->fence->f, 1);
        fr_unref(d, u->fence);
        u->fence = NULL;
    }
    u->used = 0;
    u->ncmd = 0;
    for (int k = 0; k < STREAM_CHUNKS; k++) d->stream[d->slot].ch[k].used = d->stream[d->slot].ch[k].staged = 0;
    d->stream[d->slot].cur = 0;
    d->stream[d->slot].warned = false;
}

// ---- submit ------------------------------------------------------------------------------------------

// Submit the open command buffer with a fence. Only the current upload slot can have copies in it (slot_next submits
// before it moves on), and it remembers the fence; wait: block until the GPU is done.
static void stream_commit(GpuDevice *d);

static void submit_cb(GpuDevice *d, bool wait)
{
    if (!d->cb) return;
    stream_commit(d);   // (the vertex data this command buffer draws with, on a command buffer committed before it)
    SDL_GPUFence *f = SDL_SubmitGPUCommandBufferAndAcquireFence(d->cb);
    d->cb = NULL;
    if (!f) {
        if (!gfx_gpu_note_failure("submit")) SDL_Log("gfx: submit failed: %s", SDL_GetError());
        return;
    }
    if (wait) SDL_WaitForGPUFences(d->dev, true, &f, 1);
    FenceRef *fr = SDL_calloc(1, sizeof *fr);
    fr->f = f, fr->refs = 1;
    UpSlot *u = &d->up[d->slot];
    if (u->in_cb) {
        fr_unref(d, u->fence);   // (an older submit: this one finishes after it)
        u->fence = fr_ref(fr);
        u->in_cb = false;
    }
    for (struct GfxReadback *r = d->rb_queued; r;) {
        struct GfxReadback *nx = r->next;
        r->fence = fr_ref(fr), r->queued = false, r->next = NULL;
        r = nx;
    }
    d->rb_queued = NULL;
    fr_unref(d, fr);
}

// ---- device ------------------------------------------------------------------------------------------

static void gpu_pre_window_setup(void) {}

static SDL_WindowFlags gpu_window_flags(void)
{
#ifdef __APPLE__
    return SDL_WINDOW_METAL;
#else
    return 0;
#endif
}

static void gpu_headless_hints(void)
{
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
    g_headless = true;
}

static void apply_present_mode(GpuDevice *d)
{
    if (!d->live) return;
    SDL_GPUPresentMode m = d->vsync ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_IMMEDIATE;
    if (!SDL_WindowSupportsGPUPresentMode(d->dev, d->win, m)) m = d->vsync ? SDL_GPU_PRESENTMODE_VSYNC : SDL_GPU_PRESENTMODE_MAILBOX;
    if (!SDL_WindowSupportsGPUPresentMode(d->dev, d->win, m)) m = SDL_GPU_PRESENTMODE_VSYNC;
    if (!SDL_SetGPUSwapchainParameters(d->dev, d->win, SDL_GPU_SWAPCHAINCOMPOSITION_SDR, m))
        SDL_Log("gfx: SDL_SetGPUSwapchainParameters: %s", SDL_GetError());
    d->swap_fmt = SDL_GetGPUSwapchainTextureFormat(d->dev, d->win);
}

static void gpu_device_destroy(GfxDevice *g);

// Windows: Vulkan (the SPIR-V as is: no translation, no system compiler in the chain) unless measured otherwise; D3D12 is the fallback.
#ifndef GFX_GPU_DEFAULT_DRIVER
#ifdef _WIN32
#define GFX_GPU_DEFAULT_DRIVER "vulkan"
#else
#define GFX_GPU_DEFAULT_DRIVER NULL
#endif
#endif

bool gfx_gpu_driver_forced(void)
{
    const char *e = SDL_getenv("SM_GPU_DRIVER");
    return e && e[0];
}

const char *gfx_gpu_driver_choice(void)
{
    const char *e = SDL_getenv("SM_GPU_DRIVER");
    return e && e[0] ? e : GFX_GPU_DEFAULT_DRIVER;
}

static GfxDevice *gpu_device_create(SDL_Window *win, bool vsync)
{
    if (!g_headless && !win) return NULL;
    GpuDevice *d = SDL_calloc(1, sizeof *d);
    if (!d) return NULL;
    d->base.ops = &gfx_gpu_ops;
    d->win = win;
    d->vsync = vsync;
    d->limiter = true;
    d->clear[3] = 1.0F;
    d->swap_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    // The formats gfx_shader.c can make (docs/sdl_gpu_port.md "Windows and Linux"): Metal takes the MSL it writes from SPIR-V (not
    // METALLIB too: Dear ImGui's backend would then prefer its precompiled blob); Vulkan the SPIR-V as is; D3D12 DXBC (SPIR-V ->
    // HLSL -> the system's d3dcompiler; never DXIL, which needs DXC shipped). The driver is gfx_gpu_driver_choice()'s.
#ifdef __APPLE__
    SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_MSL;
#elif defined(_WIN32)
    SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_DXBC;
#else
    SDL_GPUShaderFormat formats = SDL_GPU_SHADERFORMAT_SPIRV;
#endif
    const char *want = gfx_gpu_driver_choice();
    const char *agility = SDL_getenv("SM_D3D12_AGILITY");   // (debugging on Windows: a vendored D3D12 Agility SDK, VERSION[:PATH],
    if (agility && agility[0]) {                            //  for its debug layer's messages with SM_GPU_DEBUG; PATH default .\D3D12\)
        SDL_PropertiesID pr = SDL_CreateProperties();
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_SPIRV) != 0);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXBC_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_DXBC) != 0);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, (formats & SDL_GPU_SHADERFORMAT_MSL) != 0);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, SDL_getenv("SM_GPU_DEBUG") != NULL);
        if (want) SDL_SetStringProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, want);
        SDL_SetNumberProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_D3D12_AGILITY_SDK_VERSION_NUMBER, SDL_atoi(agility));
        const char *colon = SDL_strchr(agility, ':');
        SDL_SetStringProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_D3D12_AGILITY_SDK_PATH_STRING, colon && colon[1] ? colon + 1 : ".\\D3D12\\");
        d->dev = SDL_CreateGPUDeviceWithProperties(pr);
        SDL_DestroyProperties(pr);
    } else {
#ifdef __ANDROID__
        SDL_PropertiesID pr = SDL_CreateProperties();
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_CLIP_DISTANCE_BOOLEAN, false);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_DEPTH_CLAMPING_BOOLEAN, false);
        SDL_SetBooleanProperty(pr, SDL_PROP_GPU_DEVICE_CREATE_FEATURE_INDIRECT_DRAW_FIRST_INSTANCE_BOOLEAN, false);
        d->dev = SDL_CreateGPUDeviceWithProperties(pr);
        SDL_DestroyProperties(pr);
#else
        d->dev = SDL_CreateGPUDevice(formats, SDL_getenv("SM_GPU_DEBUG") != NULL, want);
#endif
    }
    if (!d->dev && want && !gfx_gpu_driver_forced()) {   // (the preferred driver failed: let SDL try the others it has)
        SDL_Log("gfx: SDL_GPU driver %s: %s; trying the others", want, SDL_GetError());
        d->dev = SDL_CreateGPUDevice(formats, SDL_getenv("SM_GPU_DEBUG") != NULL, NULL);
    }
    if (!d->dev) {
        SDL_Log("gfx: SDL_CreateGPUDevice: %s", SDL_GetError());
        SDL_free(d);
        return NULL;
    }
    snprintf(d->driver, sizeof d->driver, "SDL_GPU (%s)", SDL_GetGPUDeviceDriver(d->dev));
#ifdef _WIN32
    d3d12_debug_attach(d->dev);
#endif
    const char *mb = SDL_getenv("SM_GFX_UPLOAD_MB");
    int n = mb ? SDL_atoi(mb) : UPLOAD_DEFAULT_MB;
    d->up_cap = (u32)(n < 1 ? 1 : n > 256 ? 256 : n) << 20;
    if (!g_headless) {   // live: the window is the device's
        if (!SDL_ClaimWindowForGPUDevice(d->dev, win)) {
            SDL_Log("gfx: SDL_ClaimWindowForGPUDevice: %s", SDL_GetError());
            gpu_device_destroy(&d->base);
            return NULL;
        }
        d->live = true;
        apply_present_mode(d);
    }
    g_gpu = d;
    return &d->base;
}

static SDL_GPUTexture *make_texture_levels(SDL_GPUDevice *dev, u32 w, u32 h, SDL_GPUTextureFormat f, SDL_GPUTextureUsageFlags usage, u32 levels);
static SDL_GPUTexture *make_texture(SDL_GPUDevice *dev, u32 w, u32 h, SDL_GPUTextureFormat f, SDL_GPUTextureUsageFlags usage)
{
    return make_texture_levels(dev, w, h, f, usage, 1);
}

static SDL_GPUTexture *make_texture_levels(SDL_GPUDevice *dev, u32 w, u32 h, SDL_GPUTextureFormat f, SDL_GPUTextureUsageFlags usage, u32 levels)
{
    SDL_GPUTextureCreateInfo ci;
    SDL_zero(ci);
    ci.type = SDL_GPU_TEXTURETYPE_2D;
    ci.format = f;
    ci.usage = usage;
    ci.width = w;
    ci.height = h;
    ci.layer_count_or_depth = 1;
    ci.num_levels = levels ? levels : 1;
    ci.sample_count = SDL_GPU_SAMPLECOUNT_1;
    SDL_GPUTexture *t = SDL_CreateGPUTexture(dev, &ci);
    if (!t) SDL_Log("gfx: texture %ux%u (format %d): %s", w, h, (int)f, SDL_GetError());
    return t;
}

static void gpu_device_destroy(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (d->dev) {
        if (d->cb) submit_cb(d, false);
        SDL_WaitForGPUIdle(d->dev);
        if (d->pc) gfx_pipeline_cache_destroy(d->pc);
        for (int i = 0; i < GFX_GPU_UPLOAD_SLOTS; i++)
            for (int k = 0; k < STREAM_CHUNKS; k++) {
                if (d->stream[i].ch[k].buf) SDL_ReleaseGPUBuffer(d->dev, d->stream[i].ch[k].buf);
                if (d->stream[i].ch[k].tb) {
                    SDL_UnmapGPUTransferBuffer(d->dev, d->stream[i].ch[k].tb);
                    SDL_ReleaseGPUTransferBuffer(d->dev, d->stream[i].ch[k].tb);
                }
            }
        for (int i = 0; i < 8; i++)
            if (d->smp[i].s) SDL_ReleaseGPUSampler(d->dev, d->smp[i].s);
        if (d->cap_col) SDL_ReleaseGPUTexture(d->dev, d->cap_col);
        if (d->cap_dep) SDL_ReleaseGPUTexture(d->dev, d->cap_dep);
        for (int i = 0; i < GFX_GPU_UPLOAD_SLOTS; i++) {
            UpSlot *u = &d->up[i];
            fr_unref(d, u->fence);
            if (u->tb) {
                SDL_UnmapGPUTransferBuffer(d->dev, u->tb);
                SDL_ReleaseGPUTransferBuffer(d->dev, u->tb);
            }
            SDL_free(u->cmds);
        }
        if (d->dl) SDL_ReleaseGPUTransferBuffer(d->dev, d->dl);
        if (d->off.col) SDL_ReleaseGPUTexture(d->dev, d->off.col);
        if (d->off.dep) SDL_ReleaseGPUTexture(d->dev, d->off.dep);
        if (d->live_dep) SDL_ReleaseGPUTexture(d->dev, d->live_dep);
        if (d->live) SDL_ReleaseWindowFromGPUDevice(d->dev, d->win);
        SDL_DestroyGPUDevice(d->dev);
    }
    if (g_gpu == d) g_gpu = NULL;
    SDL_free(d);
}

static const char *gpu_device_driver(GfxDevice *g) { return DEV(g)->driver; }
static void *gpu_native_context(GfxDevice *g) { (void)g; return NULL; }

static bool gpu_set_offscreen(GfxDevice *g, u32 w, u32 h)
{
    GpuDevice *d = DEV(g);
    SDL_GPUTextureUsageFlags cu = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    if (d->off.col || d->off.dep) {   // (again: a resized headless run, the --shell-nav "resize:" step; the old textures go once the GPU is done)
        SDL_WaitForGPUIdle(d->dev);
        if (d->off.col) SDL_ReleaseGPUTexture(d->dev, d->off.col);
        if (d->off.dep) SDL_ReleaseGPUTexture(d->dev, d->off.dep);
        d->off.col = d->off.dep = NULL;
    }
    d->off.col = make_texture(d->dev, w, h, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, cu);
    d->off.dep = make_texture(d->dev, w, h, GPU_DEPTH_FORMAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
    if (!d->off.col || !d->off.dep) return false;
    d->off.w = w, d->off.h = h, d->off.fmt = GFX_FMT_RGBA8;
    d->offscreen = true;
    d->swap_fmt = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    d->screen = d->off;
    return true;
}

static void gpu_set_vsync(GfxDevice *g, bool on)
{
    GpuDevice *d = DEV(g);
    d->vsync = on;
    apply_present_mode(d);
}

static void gpu_set_gpu_sync(GfxDevice *g, bool on) { DEV(g)->gpu_sync = on; }

static void gpu_set_frame_limiter(GfxDevice *g, bool on)
{
    GpuDevice *d = DEV(g);
    d->limiter = on;
#ifdef _WIN32
    if (on && !d->warned_limiter) {   // FRONTEND §3.9 "SDL_GPU": the Windows pacer is not ported to this backend yet
        d->warned_limiter = true;
        SDL_Log("gfx: gpu backend: the Windows frame limiter is not ported yet (no pacing beyond the present mode)");
    }
#endif
}

static void gpu_last_submit(const GfxDevice *g, u64 *swap_ns, u64 *sync_ns)
{
    const GpuDevice *d = (const GpuDevice *)g;
    *swap_ns = d->swap_ns;
    *sync_ns = d->sync_ns;
}

static u64 gpu_last_pace(const GfxDevice *g)
{
    (void)g;
    return 0;
}

// ---- frames ------------------------------------------------------------------------------------------

static void gpu_clear(f32 r, f32 g, f32 b)
{
    if (!g_gpu) return;
    g_gpu->clear[0] = r, g_gpu->clear[1] = g, g_gpu->clear[2] = b, g_gpu->clear[3] = 1.0F;
}

static GfxFrameResult gpu_frame_begin(GfxDevice *g, u32 *w, u32 *h)
{
    GpuDevice *d = DEV(g);
    d->acquire_ns = 0;
    {   // (tests, $SM_GPU_TEST_LOST=N: the device taken as lost at frame N, as a hang would be)
        static s64 lose_at = -2, frames;
        if (lose_at == -2) lose_at = SDL_getenv("SM_GPU_TEST_LOST") ? SDL_atoi(SDL_getenv("SM_GPU_TEST_LOST")) : -1;
        if (lose_at >= 0 && frames++ == lose_at) {
            SDL_SetError("SM_GPU_TEST_LOST (0x887A0006)");
            gfx_gpu_note_failure("a test");
        }
    }
    if (gfx_gpu_is_lost()) {   // (a lost device gets no more work: the app sees the frame fail and the loss, gfx_device_lost)
        d->in_frame = false;
        *w = *h = 0;
        return GFX_FRAME_FAIL;
    }
    if (d->rp) {   // a pass left open by the last frame: close it (a renderer bug, logged)
        SDL_Log("gfx: frame begins with a render pass open; ending it");
        SDL_EndGPURenderPass(d->rp);
        d->rp = NULL;
    }
    slot_next(d);
    d->in_frame = false;
    if (d->offscreen) {   // headless: the offscreen target, never presented
        d->screen = d->off;
    } else {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(d->win, &pw, &ph);
        SDL_WindowFlags wf = SDL_GetWindowFlags(d->win);
        // As the gl backend: an occluded or minimized macOS window blocks a vsynced present, so it isn't drawn.
        if (pw <= 0 || ph <= 0 || (wf & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED))) {
            *w = *h = 0;
            return GFX_FRAME_SKIP;
        }
        if (!gfx_gpu_cmdbuf(g)) return GFX_FRAME_FAIL;
        gfx_gpu_upload_flush(g);
        SDL_GPUTexture *sw = NULL;
        u32 sw_w = 0, sw_h = 0;
        u64 t0 = SDL_GetTicksNS();
        // (waits for a free swapchain image: the frames in flight limit is what paces a vsynced frame, as the swap does in gl)
        bool ok = SDL_WaitAndAcquireGPUSwapchainTexture(d->cb, d->win, &sw, &sw_w, &sw_h);
        d->acquire_ns = SDL_GetTicksNS() - t0;
        if (!ok) {
            if (!gfx_gpu_note_failure("acquiring the swapchain image")) SDL_Log("gfx: SDL_WaitAndAcquireGPUSwapchainTexture: %s", SDL_GetError());
            submit_cb(d, false);
            return GFX_FRAME_FAIL;
        }
        if (!sw) {   // nothing to draw into this time (hidden by the system): the frame is skipped
            submit_cb(d, false);
            *w = *h = 0;
            return GFX_FRAME_SKIP;
        }
        if (!d->live_dep || d->live_dep_w != sw_w || d->live_dep_h != sw_h) {
            if (d->live_dep) SDL_ReleaseGPUTexture(d->dev, d->live_dep);
            d->live_dep = make_texture(d->dev, sw_w, sw_h, GPU_DEPTH_FORMAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
            d->live_dep_w = sw_w, d->live_dep_h = sw_h;
        }
        d->screen.col = sw;
        d->screen.dep = d->live_dep;
        d->screen.w = sw_w, d->screen.h = sw_h;
        d->screen.fmt = GFX_FMT_RGBA8;
    }
    d->in_frame = true;
    d->screen_cleared = d->screen_depth_cleared = false;
    *w = d->screen.w, *h = d->screen.h;
    return GFX_FRAME_OK;
}

static SDL_GPULoadOp sdl_load(GfxLoadOp o)
{
    return o == GFX_LOAD_CLEAR ? SDL_GPU_LOADOP_CLEAR : o == GFX_LOAD_DONT_CARE ? SDL_GPU_LOADOP_DONT_CARE : SDL_GPU_LOADOP_LOAD;
}

static bool begin_pass(GfxDevice *g, const GfxPassDesc *pd, bool remember);

static bool gpu_pass_begin(GfxDevice *g, const GfxPassDesc *pd) { return begin_pass(g, pd, true); }

static bool begin_pass(GfxDevice *g, const GfxPassDesc *pd, bool remember)
{
    GpuDevice *d = DEV(g);
    if (d->rp) {
        SDL_Log("gfx: gfx_pass_begin inside an open pass");
        return false;
    }
    GfxTarget *t = pd->target ? pd->target : &d->screen;
    bool is_screen = t == &d->screen;
    if (is_screen && !d->in_frame) {
        SDL_Log("gfx: gfx_pass_begin on the screen outside a frame");
        return false;
    }
    if (!t->col || !gfx_gpu_cmdbuf(g)) return false;
    gfx_gpu_upload_flush(g);
    SDL_GPUColorTargetInfo ci;
    SDL_zero(ci);
    ci.texture = t->col;
    ci.store_op = SDL_GPU_STOREOP_STORE;
    ci.load_op = sdl_load(pd->color_load);
    ci.clear_color = (SDL_FColor){ pd->clear_color[0], pd->clear_color[1], pd->clear_color[2], pd->clear_color[3] };
    if (is_screen && !d->screen_cleared) {   // the screen starts every frame as gfx_clear said
        if (pd->color_load != GFX_LOAD_CLEAR) ci.clear_color = (SDL_FColor){ d->clear[0], d->clear[1], d->clear[2], d->clear[3] };
        ci.load_op = SDL_GPU_LOADOP_CLEAR;
        d->screen_cleared = true;
    }
    SDL_GPUDepthStencilTargetInfo di;
    SDL_zero(di);
    bool use_depth = t->dep && !pd->no_depth;
    if (use_depth) {
        di.texture = t->dep;
        di.load_op = sdl_load(pd->depth_load);
        di.clear_depth = pd->clear_depth;
        di.store_op = pd->keep_depth ? SDL_GPU_STOREOP_STORE : SDL_GPU_STOREOP_DONT_CARE;
        di.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        di.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        if (is_screen && !d->screen_depth_cleared) {
            if (pd->depth_load != GFX_LOAD_CLEAR) di.clear_depth = 1.0F;
            di.load_op = SDL_GPU_LOADOP_CLEAR;
            d->screen_depth_cleared = true;
        }
    }
    d->rp = SDL_BeginGPURenderPass(d->cb, &ci, 1, use_depth ? &di : NULL);
    d->pass_serial++;
    drawlog_pass(d->pass_serial, t->w, t->h, is_screen ? -1 : (int)t->fmt, use_depth, ci.load_op == SDL_GPU_LOADOP_CLEAR);
    if (!d->rp) SDL_Log("gfx: SDL_BeginGPURenderPass: %s", SDL_GetError());
    if (d->rp && remember) {
        d->cur_pd = *pd;
        d->cur_screen = is_screen;
        d->cur_color = sdl_format(t->fmt);
        d->cur_depth = use_depth ? GPU_DEPTH_FORMAT : SDL_GPU_TEXTUREFORMAT_INVALID;
        if (is_screen) d->cur_color = d->swap_fmt;
        d->cur_pd.target = is_screen ? NULL : pd->target;
    }
    return d->rp != NULL;
}

// ---- phase 2a: pass splits, the stream ring, samplers ------------------------------------------------

GfxDevice *gfx_gpu_current(void) { return g_gpu ? &g_gpu->base : NULL; }

GfxPipelineCache *gfx_gpu_pipelines(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->pc) d->pc = gfx_pipeline_cache_create(d->dev);
    return d->pc;
}

bool gfx_gpu_pass_formats(GfxDevice *g, SDL_GPUTextureFormat *color, SDL_GPUTextureFormat *depth)
{
    GpuDevice *d = DEV(g);
    if (!d->rp) return false;
    *color = d->cur_color;
    *depth = d->cur_depth;
    return true;
}

bool gfx_gpu_pass_sync(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->rp || !d->up[d->slot].ncmd) return true;
    SDL_EndGPURenderPass(d->rp);
    d->rp = NULL;
    gfx_gpu_upload_flush(g);
    GfxPassDesc pd = d->cur_pd;   // resume: keep what the pass drew
    pd.color_load = GFX_LOAD_LOAD;
    pd.depth_load = GFX_LOAD_LOAD;
    pd.keep_depth = true;
    return begin_pass(g, &pd, false);
}

// The stream ring's writes not copied yet, copied now on a command buffer of their own, submitted at once: it runs before the command buffer
// about to be submitted (the queue keeps the order), whose draws read them. The slot's fence (in_cb, set by the writes) covers both.
static void stream_commit(GpuDevice *d)
{
    typeof(d->stream[0]) *s = &d->stream[d->slot];
    bool any = false;
    for (u32 k = 0; k <= s->cur && k < STREAM_CHUNKS; k++) any |= s->ch[k].staged < s->ch[k].used && s->ch[k].tb;
    if (!any || gfx_gpu_is_lost()) return;
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(d->dev);
    if (!cb) {
        SDL_Log("gfx: stream ring copy: %s", SDL_GetError());
        return;
    }
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    for (u32 k = 0; k <= s->cur && k < STREAM_CHUNKS; k++) {
        typeof(s->ch[0]) *c = &s->ch[k];
        if (c->staged >= c->used || !c->tb) continue;
        SDL_GPUTransferBufferLocation src = { c->tb, c->staged };
        SDL_GPUBufferRegion dst = { c->buf, c->staged, c->used - c->staged };
        SDL_UploadToGPUBuffer(cp, &src, &dst, false);
        c->staged = c->used;
    }
    SDL_EndGPUCopyPass(cp);
    if (!SDL_SubmitGPUCommandBuffer(cb)) gfx_gpu_note_failure("the stream ring's copy");
}

// A chunk of the vertex ring made (its GPU buffer and its staging buffer, mapped); false, logged, when the device has no room.
static bool stream_chunk(GpuDevice *d, u32 slot, u32 k)
{
    typeof(d->stream[0].ch[0]) *c = &d->stream[slot].ch[k];
    if (c->buf) return true;
    SDL_GPUBufferCreateInfo ci;
    SDL_zero(ci);
    ci.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    ci.size = d->stream_cap;
    c->buf = SDL_CreateGPUBuffer(d->dev, &ci);
    SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, d->stream_cap, 0 };
    c->tb = c->buf ? SDL_CreateGPUTransferBuffer(d->dev, &ti) : NULL;
    c->map = c->tb ? SDL_MapGPUTransferBuffer(d->dev, c->tb, false) : NULL;   // (kept mapped, as the upload slots)
    if (!c->buf || !c->map) {
        SDL_Log("gfx: stream ring buffer (%u MB): %s", d->stream_cap >> 20, SDL_GetError());
        if (c->tb) SDL_ReleaseGPUTransferBuffer(d->dev, c->tb);
        if (c->buf) SDL_ReleaseGPUBuffer(d->dev, c->buf);
        c->buf = NULL, c->tb = NULL, c->map = NULL;
        return false;
    }
    if (k) SDL_Log("gfx: stream ring: slot %u grew to %u chunks (%u MB): a frame wrote more than %u MB of vertices", slot, k + 1, (k + 1) * (d->stream_cap >> 20), k * (d->stream_cap >> 20));
    return true;
}

bool gfx_gpu_stream_write(GfxDevice *g, const void *data, u32 size, SDL_GPUBufferBinding *out)
{
    GpuDevice *d = DEV(g);
    if (!size) return false;
    if (!d->stream_cap) {
        const char *mb = SDL_getenv("SM_GFX_STREAM_MB");
        int n = mb ? SDL_atoi(mb) : 8;
        d->stream_cap = (u32)(n < 1 ? 1 : n > 256 ? 256 : n) << 20;
    }
    typeof(d->stream[0]) *s = &d->stream[d->slot];
    if (!stream_chunk(d, d->slot, s->cur)) return false;
    // The vertices are staged here, not through the upload ring: a copy recorded in the frame's command buffer can't be inside a pass,
    // so every 2D batch used to end the open pass and begin it again (load and store of the whole target: on the select screen's canvas,
    // 400+ times a frame, most of the GPU's frame). stream_commit copies them before the frame's command buffer runs. Nor do they spend
    // the upload slot's budget any more (a big texture upload once starved them: the frame's 2D draws skipped).
    u32 at = (s->ch[s->cur].used + 255u) & ~255u;
    if ((at > d->stream_cap || size > d->stream_cap - at) && size <= d->stream_cap && s->cur + 1 < STREAM_CHUNKS) {
        const bool fresh = !s->ch[s->cur + 1].buf;
        if (fresh) ring_report("chunk full", s->ch[s->cur].used, d->stream_cap);   // (who filled it, once per chunk made)
        if (stream_chunk(d, d->slot, s->cur + 1)) s->cur++, at = 0;
    }   // (this chunk is full: the frame goes on in the next; the frame's skipped draws were the select screen's flash, 2026-12-17)
    typeof(s->ch[0]) *c = &s->ch[s->cur];
#if defined(__GNUC__) || defined(__clang__)
    ring_note(__builtin_return_address(0), (at - c->used) + size);
#endif
    if (at > d->stream_cap || size > d->stream_cap - at) {
        if (!s->warned) {
            SDL_Log("gfx: stream ring spent this frame (%u chunks of %u bytes, %u asked); draws are skipped until the next frame", s->cur + 1, d->stream_cap, size);
            ring_report("spent", c->used, d->stream_cap);
        }
        s->warned = true;
        return false;
    }
    memcpy(c->map + at, data, size);
    c->used = at + size;
    d->up[d->slot].in_cb = true;   // (the slot is reused only after the fence of the submit that draws with this)
    if (!gfx_gpu_pass_sync(g)) return false;   // (other uploads queued for this draw, a glyph atlas band: still a split)
    out->buffer = c->buf;
    out->offset = at;
    return true;
}

SDL_GPUSampler *gfx_gpu_sampler(GfxDevice *g, bool linear, bool mips, bool repeat)
{
    GpuDevice *d = DEV(g);
    int k = (linear ? 1 : 0) | (mips ? 2 : 0) | (repeat ? 4 : 0);
    if (!d->smp[k].s) {
        SDL_GPUSamplerCreateInfo si;
        SDL_zero(si);
        si.min_filter = si.mag_filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        si.mipmap_mode = mips && linear ? SDL_GPU_SAMPLERMIPMAPMODE_LINEAR : SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        si.address_mode_u = si.address_mode_v = si.address_mode_w = repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        si.max_lod = mips ? 1000.0F : 0.0F;
        d->smp[k].s = SDL_CreateGPUSampler(d->dev, &si);
        if (!d->smp[k].s) SDL_Log("gfx: sampler: %s", SDL_GetError());
    }
    return d->smp[k].s;
}

static void gpu_pass_end(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->rp) return;
    SDL_EndGPURenderPass(d->rp);
    d->rp = NULL;
}

// A frame in which nothing was drawn to the screen still shows the clear colour.
static void clear_screen_if_untouched(GpuDevice *d)
{
    if (!d->in_frame || d->screen_cleared || !d->screen.col) return;
    GfxPassDesc pd = gfx_pass_clear(NULL, d->clear[0], d->clear[1], d->clear[2], d->clear[3]);
    pd.no_depth = true;
    if (gpu_pass_begin(&d->base, &pd)) gpu_pass_end(&d->base);
}

static void gpu_frame_submit(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    d->swap_ns = d->sync_ns = 0;
    if (!d->in_frame) return;
    if (d->rp) {
        SDL_Log("gfx: frame submitted with a render pass open; ending it");
        gpu_pass_end(g);
    }
    clear_screen_if_untouched(d);
    if (!gfx_gpu_cmdbuf(g)) return;
    gfx_gpu_upload_flush(g);
    u64 t0 = SDL_GetTicksNS();
    gfx_gpu_debug_poll("the frame's commands");
    submit_cb(d, d->gpu_sync || d->offscreen);   // (presents the swapchain image it acquired; a headless frame waits so nothing queues up)
    u64 t1 = SDL_GetTicksNS();
    // submit_cb waits inside when gpu_sync is on: the whole call is then the "sync" and the encode/present part is not
    // separable; report the wait as sync and the acquire wait (the vsync pacing point) as the swap.
    d->swap_ns = d->acquire_ns + (d->gpu_sync ? 0 : t1 - t0);
    d->sync_ns = d->gpu_sync ? t1 - t0 : 0;
    d->in_frame = false;
    d->screen.col = d->offscreen ? d->off.col : NULL;
}

// ---- readback ----------------------------------------------------------------------------------------

// Copy a colour texture to `dst` (w*h*bpp bytes, rows top first: SDL_GPU's origin) and wait for it.
static bool read_texture(GpuDevice *d, SDL_GPUTexture *tex, u32 w, u32 h, size_t bpp, void *dst)
{
    size_t size = (size_t)w * h * bpp;
    if (d->rp) {
        SDL_Log("gfx: readback inside a render pass");
        return false;
    }
    if (size > 0xFFFFFFFFu) return false;
    if (d->in_frame && !d->offscreen) {
        // The wait submits the frame's command buffer, which holds the swapchain image: SDL presents it there, half drawn (a black
        // frame), and the rest of the frame draws into an image already shown. Read before gfx_frame_begin, or gfx_gpu_readback_*.
        if (!d->warned_frame_read) SDL_Log("gfx: a blocking readback (%ux%u) inside a window's frame refused: it would present the frame half drawn", w, h);
        d->warned_frame_read = true;
        return false;
    }
    if (d->dl_cap < size) {
        if (d->dl) SDL_ReleaseGPUTransferBuffer(d->dev, d->dl);
        SDL_GPUTransferBufferCreateInfo ci = { SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, (u32)size, 0 };
        d->dl = SDL_CreateGPUTransferBuffer(d->dev, &ci);
        d->dl_cap = d->dl ? (u32)size : 0;
        if (!d->dl) {
            SDL_Log("gfx: readback buffer: %s", SDL_GetError());
            return false;
        }
    }
    if (!gfx_gpu_cmdbuf(&d->base)) return false;
    gfx_gpu_upload_flush(&d->base);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(d->cb);
    SDL_GPUTextureRegion reg;
    SDL_zero(reg);
    reg.texture = tex;
    reg.w = w, reg.h = h, reg.d = 1;
    SDL_GPUTextureTransferInfo ti = { d->dl, 0, w, h };
    SDL_DownloadFromGPUTexture(cp, &reg, &ti);
    SDL_EndGPUCopyPass(cp);
    submit_cb(d, true);
    void *m = SDL_MapGPUTransferBuffer(d->dev, d->dl, false);
    if (!m) return false;
    memcpy(dst, m, size);
    SDL_UnmapGPUTransferBuffer(d->dev, d->dl);
    return true;
}

static bool gpu_read_pixels(GfxDevice *g, u32 w, u32 h, void *rgba)
{
    GpuDevice *d = DEV(g);
    if (!d || !w || !h) return false;
    if (!d->offscreen) {   // a swapchain image is not readable (Metal: framebuffer-only); screenshots are headless
        if (!d->warned_live_read) SDL_Log("gfx: gpu backend: a live swapchain can't be read back (screenshots run headless)");
        d->warned_live_read = true;
        return false;
    }
    if (w != d->off.w || h != d->off.h) return false;
    clear_screen_if_untouched(d);
    return read_texture(d, d->off.col, w, h, 4, rgba);
}

// ---- targets -----------------------------------------------------------------------------------------

static GfxTarget *target_create_levels(GfxDevice *g, u32 w, u32 h, GfxFormat fmt, bool depth, u32 levels)
{
    GpuDevice *d = DEV(g);
    GfxTarget *t = SDL_calloc(1, sizeof *t);
    if (!t) return NULL;
    t->w = w, t->h = h, t->fmt = fmt;
    t->col = make_texture_levels(d->dev, w, h, sdl_format(fmt), SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, levels);
    if (depth) t->dep = make_texture(d->dev, w, h, GPU_DEPTH_FORMAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);   // (sampleable: the match scene's composite carries it to the screen, postfx.c)
    if (!t->col || (depth && !t->dep)) {
        if (t->col) SDL_ReleaseGPUTexture(d->dev, t->col);
        if (t->dep) SDL_ReleaseGPUTexture(d->dev, t->dep);
        SDL_free(t);
        return NULL;
    }
    return t;
}


static GfxTarget *gpu_target_create(GfxDevice *g, u32 w, u32 h, GfxFormat fmt, bool depth) { return target_create_levels(g, w, h, fmt, depth, 1); }

GfxTarget *gfx_gpu_target_create_levels(GfxDevice *g, u32 w, u32 h, GfxFormat fmt, u32 levels) { return target_create_levels(g, w, h, fmt, false, levels); }

static void gpu_target_destroy(GfxDevice *g, GfxTarget *t)
{
    GpuDevice *d = DEV(g);
    if (t->col) SDL_ReleaseGPUTexture(d->dev, t->col);   // (released when the GPU is done with it)
    if (t->dep) SDL_ReleaseGPUTexture(d->dev, t->dep);
    SDL_free(t);
}

static GfxTarget *gpu_screen_target(GfxDevice *g) { return &DEV(g)->screen; }

static void gpu_target_size(const GfxTarget *t, u32 *w, u32 *h)
{
    *w = t->w, *h = t->h;
}

static bool gpu_target_read(GfxDevice *g, GfxTarget *t, void *dst)
{
    GpuDevice *d = DEV(g);
    if (t == &d->screen) return gpu_read_pixels(g, t->w, t->h, dst);
    return read_texture(d, t->col, t->w, t->h, format_bpp(t->fmt), dst);
}

// ---- phase 2b: readbacks without a stall, mips, copies, pass interruptions ---------------------------------

GfxReadback *gfx_gpu_readback_create(GfxDevice *g, u32 size)
{
    GpuDevice *d = DEV(g);
    struct GfxReadback *r = SDL_calloc(1, sizeof *r);
    if (!r) return NULL;
    SDL_GPUTransferBufferCreateInfo ci = { SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, size, 0 };
    r->tb = SDL_CreateGPUTransferBuffer(d->dev, &ci);
    r->size = size;
    if (!r->tb) {
        SDL_Log("gfx: readback buffer: %s", SDL_GetError());
        SDL_free(r);
        return NULL;
    }
    return r;
}

void gfx_gpu_readback_destroy(GfxDevice *g, GfxReadback *r)
{
    GpuDevice *d = DEV(g);
    if (!r) return;
    for (struct GfxReadback **p = &d->rb_queued; *p; p = &(*p)->next)
        if (*p == r) {
            *p = r->next;
            break;
        }
    fr_unref(d, r->fence);
    SDL_ReleaseGPUTransferBuffer(d->dev, r->tb);
    SDL_free(r);
}

bool gfx_gpu_readback_start(GfxDevice *g, GfxReadback *r, SDL_GPUTexture *tex, u32 w, u32 h, u32 bpp)
{
    GpuDevice *d = DEV(g);
    if (!r || r->busy || d->rp || (size_t)w * h * bpp > r->size || !gfx_gpu_cmdbuf(g)) return false;
    gfx_gpu_upload_flush(g);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(d->cb);
    SDL_GPUTextureRegion reg;
    SDL_zero(reg);
    reg.texture = tex;
    reg.w = w, reg.h = h, reg.d = 1;
    SDL_GPUTextureTransferInfo ti = { r->tb, 0, w, h };
    SDL_DownloadFromGPUTexture(cp, &reg, &ti);
    SDL_EndGPUCopyPass(cp);
    r->busy = r->queued = true;
    r->next = d->rb_queued, d->rb_queued = r;
    return true;
}

bool gfx_gpu_readback_poll(GfxDevice *g, GfxReadback *r, void *dst, u32 size)
{
    GpuDevice *d = DEV(g);
    if (!r || !r->busy || r->queued || !r->fence || !SDL_QueryGPUFence(d->dev, r->fence->f)) return false;
    void *m = SDL_MapGPUTransferBuffer(d->dev, r->tb, false);
    if (m) {
        memcpy(dst, m, size < r->size ? size : r->size);
        SDL_UnmapGPUTransferBuffer(d->dev, r->tb);
    }
    fr_unref(d, r->fence);
    r->fence = NULL, r->busy = false;
    return m != NULL;
}

bool gfx_gpu_readback_busy(const GfxReadback *r) { return r && r->busy; }

bool gfx_gpu_upload_texture_now(GfxDevice *g, const SDL_GPUTextureRegion *region, const void *data, size_t size)
{
    GpuDevice *d = DEV(g);
    if (d->rp || !data || !size || size > 0xFFFFFFFFu || !gfx_gpu_cmdbuf(g)) return false;
    SDL_GPUTransferBufferCreateInfo ci = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, (u32)size, 0 };
    SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(d->dev, &ci);
    void *m = tb ? SDL_MapGPUTransferBuffer(d->dev, tb, false) : NULL;
    if (!m) {
        SDL_Log("gfx: one-shot upload buffer (%zu bytes): %s", size, SDL_GetError());
        if (tb) SDL_ReleaseGPUTransferBuffer(d->dev, tb);
        return false;
    }
    memcpy(m, data, size);
    SDL_UnmapGPUTransferBuffer(d->dev, tb);
    gfx_gpu_upload_flush(g);   // (the ring's copies first: this may overwrite a region they also write)
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(d->cb);
    SDL_GPUTextureTransferInfo ti = { tb, 0, region->w, region->h };
    SDL_UploadToGPUTexture(cp, &ti, region, false);
    SDL_EndGPUCopyPass(cp);
    SDL_ReleaseGPUTransferBuffer(d->dev, tb);   // (freed when the GPU is done with the command buffer)
    return true;
}

static void do_mips(SDL_GPUCommandBuffer *cb, void *arg) { SDL_GenerateMipmapsForGPUTexture(cb, (SDL_GPUTexture *)arg); }

bool gfx_gpu_generate_mips(GfxDevice *g, SDL_GPUTexture *tex)
{
    return gfx_gpu_pass_interrupt(g, do_mips, tex);   // (queued uploads of level 0 are recorded first)
}

bool gfx_gpu_pass_interrupt(GfxDevice *g, GfxPassFn fn, void *arg)
{
    GpuDevice *d = DEV(g);
    if (!d->rp) {
        if (gfx_gpu_cmdbuf(g)) {
            gfx_gpu_upload_flush(g);
            fn(d->cb, arg);
        }
        return true;
    }
    SDL_EndGPURenderPass(d->rp);
    d->rp = NULL;
    gfx_gpu_upload_flush(g);
    fn(d->cb, arg);
    GfxPassDesc pd = d->cur_pd;
    pd.color_load = GFX_LOAD_LOAD;
    pd.depth_load = GFX_LOAD_LOAD;
    pd.keep_depth = true;
    return begin_pass(g, &pd, false);
}

typedef struct CopyJob {
    SDL_GPUTexture *src, *dst;
    u32 w, h;
} CopyJob;

static void do_copy(SDL_GPUCommandBuffer *cb, void *arg)
{
    const CopyJob *j = arg;
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureLocation a = { j->src, 0, 0, 0, 0, 0 }, b = { j->dst, 0, 0, 0, 0, 0 };
    SDL_CopyGPUTextureToTexture(cp, &a, &b, j->w, j->h, 1, false);
    SDL_EndGPUCopyPass(cp);
}

bool gfx_gpu_copy_texture(GfxDevice *g, SDL_GPUTexture *src, SDL_GPUTexture *dst, u32 w, u32 h)
{
    CopyJob j = { src, dst, w, h };
    return gfx_gpu_pass_interrupt(g, do_copy, &j);
}

bool gfx_gpu_screen_readable(GfxDevice *g) { return DEV(g)->offscreen; }

bool gfx_gpu_pass_active_target(GfxDevice *g, GfxTarget **t)
{
    GpuDevice *d = DEV(g);
    if (!d->rp) return false;
    *t = d->cur_screen ? &d->screen : d->cur_pd.target;
    return true;
}

// The open pass's target when it is an offscreen one (a pushed mesh target), else NULL (the screen, or no pass).
GfxTarget *gfx_gpu_pass_offscreen(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    return d->rp && !d->cur_screen ? d->cur_pd.target : NULL;
}

// ---- phase 4: what the mesh renderer needs (mesh_gpu.c) ---------------------------------------------------------------------
u32 gfx_gpu_pass_serial(GfxDevice *g) { return DEV(g)->pass_serial; }

// Draw a nested piece into another target (a reflection, a bake) from inside a frame: the open pass (if any) ends, `pd` begins; pop
// resumes the first with every load op = load. The first pass must have been opened with keep_depth when it has depth (else its depth is
// discarded by the split). Two levels.
bool gfx_gpu_pass_push(GfxDevice *g, const GfxPassDesc *pd)
{
    GpuDevice *d = DEV(g);
    if (d->npstack >= 2) return false;
    typeof(d->pstack[0]) *e = &d->pstack[d->npstack];
    e->had = d->rp != NULL;
    if (e->had) {
        e->pd = d->cur_pd;
        SDL_EndGPURenderPass(d->rp);
        d->rp = NULL;
    }
    if (!begin_pass(g, pd, true)) {
        if (e->had) {   // (put the old one back)
            GfxPassDesc o = e->pd;
            o.color_load = o.depth_load = GFX_LOAD_LOAD;
            o.keep_depth = true;
            begin_pass(g, &o, true);
        }
        return false;
    }
    d->npstack++;
    return true;
}

bool gfx_gpu_pass_pop(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->npstack) return false;
    typeof(d->pstack[0]) *e = &d->pstack[--d->npstack];
    if (d->rp) {
        SDL_EndGPURenderPass(d->rp);
        d->rp = NULL;
    }
    if (!e->had) return true;
    GfxPassDesc o = e->pd;
    o.color_load = o.depth_load = GFX_LOAD_LOAD;
    o.keep_depth = true;
    return begin_pass(g, &o, true);
}

// Uploads on a command buffer of their own, submitted at once: legal inside a render pass (the main command buffer is not touched), no
// frame budget, the data is on the GPU before the frame's own command buffer (committed later) runs. For models' textures and
// vertices, and the per-draw tables the mesh pass fills mid-pass. One transfer buffer per call (freed by SDL when done).
static bool side_begin(GpuDevice *d, size_t size, const void *data, SDL_GPUTransferBuffer **tb)
{
    SDL_GPUTransferBufferCreateInfo ci = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, (u32)size, 0 };
    *tb = SDL_CreateGPUTransferBuffer(d->dev, &ci);
    void *m = *tb ? SDL_MapGPUTransferBuffer(d->dev, *tb, false) : NULL;
    if (!m) {
        SDL_Log("gfx: side upload buffer (%zu bytes): %s", size, SDL_GetError());
        if (*tb) SDL_ReleaseGPUTransferBuffer(d->dev, *tb);
        return false;
    }
    memcpy(m, data, size);
    SDL_UnmapGPUTransferBuffer(d->dev, *tb);
    return true;
}

bool gfx_gpu_side_upload_texture(GfxDevice *g, const SDL_GPUTextureRegion *region, const void *data, size_t size)
{
    GpuDevice *d = DEV(g);
    SDL_GPUTransferBuffer *tb;
    if (!data || !size || size > 0xFFFFFFFFu || gfx_gpu_is_lost() || !side_begin(d, size, data, &tb)) return false;
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(d->dev);
    if (!cb) return SDL_ReleaseGPUTransferBuffer(d->dev, tb), false;
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureTransferInfo ti = { tb, 0, region->w, region->h };
    SDL_UploadToGPUTexture(cp, &ti, region, false);
    SDL_EndGPUCopyPass(cp);
    if (!SDL_SubmitGPUCommandBuffer(cb)) gfx_gpu_note_failure("a side upload's submit");
    SDL_ReleaseGPUTransferBuffer(d->dev, tb);
    return true;
}

bool gfx_gpu_side_upload_buffer(GfxDevice *g, SDL_GPUBuffer *buf, u32 dst_offset, const void *data, u32 size)
{
    GpuDevice *d = DEV(g);
    SDL_GPUTransferBuffer *tb;
    if (!data || !size || gfx_gpu_is_lost() || !side_begin(d, size, data, &tb)) return false;
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(d->dev);
    if (!cb) return SDL_ReleaseGPUTransferBuffer(d->dev, tb), false;
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTransferBufferLocation src = { tb, 0 };
    SDL_GPUBufferRegion dst = { buf, dst_offset, size };
    SDL_UploadToGPUBuffer(cp, &src, &dst, false);
    SDL_EndGPUCopyPass(cp);
    if (!SDL_SubmitGPUCommandBuffer(cb)) gfx_gpu_note_failure("a side upload's submit");
    SDL_ReleaseGPUTransferBuffer(d->dev, tb);
    return true;
}

// ---- the screen's frame into a texture (gfx_gpu.h gfx_gpu_screen_capture_begin) ---------------------------

bool gfx_gpu_screen_capture_begin(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (d->rp || !d->in_frame || d->cap_on || !d->screen.col) return false;
    const u32 w = d->screen.w, h = d->screen.h;
    if (!d->cap_col || d->cap_w != w || d->cap_h != h || d->cap_fmt != d->swap_fmt) {
        if (d->cap_col) SDL_ReleaseGPUTexture(d->dev, d->cap_col);
        if (d->cap_dep) SDL_ReleaseGPUTexture(d->dev, d->cap_dep);
        d->cap_col = make_texture(d->dev, w, h, d->swap_fmt, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        d->cap_dep = make_texture(d->dev, w, h, GPU_DEPTH_FORMAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        d->cap_w = w, d->cap_h = h, d->cap_fmt = d->swap_fmt;
        d->cap_have = false;
        if (!d->cap_col || !d->cap_dep) {
            SDL_Log("gfx: screen capture textures (%ux%u): %s", w, h, SDL_GetError());
            if (d->cap_col) SDL_ReleaseGPUTexture(d->dev, d->cap_col);
            if (d->cap_dep) SDL_ReleaseGPUTexture(d->dev, d->cap_dep);
            d->cap_col = d->cap_dep = NULL;
            return false;
        }
    }
    d->cap_saved_col = d->screen.col, d->cap_saved_dep = d->screen.dep;
    d->cap_saved_cleared = d->screen_cleared, d->cap_saved_dcleared = d->screen_depth_cleared;
    d->screen.col = d->cap_col, d->screen.dep = d->cap_dep;
    d->screen_cleared = d->screen_depth_cleared = false;   // (its first pass clears it as a frame's first clears the screen)
    d->cap_on = true;
    return true;
}

bool gfx_gpu_screen_capture_end(GfxDevice *g)
{
    GpuDevice *d = DEV(g);
    if (!d->cap_on) return false;
    if (d->rp) gpu_pass_end(g);
    d->screen.col = d->cap_saved_col, d->screen.dep = d->cap_saved_dep;
    d->screen_cleared = d->cap_saved_cleared, d->screen_depth_cleared = d->cap_saved_dcleared;
    d->cap_on = false;
    d->cap_have = true;
    return true;
}

SDL_GPUTexture *gfx_gpu_screen_capture(GfxDevice *g, u32 *w, u32 *h)
{
    GpuDevice *d = DEV(g);
    if (!d->cap_have || !d->cap_col) return NULL;
    if (w) *w = d->cap_w;
    if (h) *h = d->cap_h;
    return d->cap_col;
}

const GfxBackendOps gfx_gpu_ops = {
    "gpu",
    gpu_pre_window_setup,
    gpu_window_flags,
    gpu_headless_hints,
    gpu_device_create,
    gpu_clear,
    gpu_device_destroy,
    gpu_device_driver,
    gpu_set_offscreen,
    gpu_set_vsync,
    gpu_native_context,
    gpu_frame_begin,
    gpu_frame_submit,
    gpu_set_gpu_sync,
    gpu_set_frame_limiter,
    gpu_last_submit,
    gpu_last_pace,
    gpu_read_pixels,
    gpu_target_create,
    gpu_target_destroy,
    gpu_screen_target,
    gpu_target_size,
    gpu_target_read,
    gpu_pass_begin,
    gpu_pass_end,
    NULL,   // (no swap interval: the frame loop waits for a lower frame rate)
};
#endif   // SM_GPU
