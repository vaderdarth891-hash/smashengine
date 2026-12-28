// gfx_gl.c — GL 3.3 core / GLES 3.0 backend of the gfx seam (ported from slosh src/gfx.c).
#include "gfx.h"
#include "gfx_backend.h"
#include "gfx_gl.h"
#include "glcompile.h"

#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <dwmapi.h>
typedef HRESULT(WINAPI *PfnDwmTiming)(HWND, DWM_TIMING_INFO *);
#endif

GLuint gfx_gl_screen_fbo;

// A render target: the colour in a texture (sampled later), the depth in a renderbuffer. w, h first (gfx.c reads them).
struct GfxTarget {
    u32 w, h;
    GfxFormat fmt;
    GLuint fbo, col, dep;
};

typedef struct GlDevice {
    GfxDevice base;   // (first: gfx.c finds the ops table through it)
    SDL_Window *win;
    SDL_GLContext ctx;
    GLuint off_fbo, off_col, off_dep;   // gfx_set_offscreen (0: the window's framebuffer)
    u32 off_w, off_h;
    u32 cur_w, cur_h;   // the screen's size this frame
    GfxTarget screen;   // gfx_screen_target (fbo: gfx_gl_screen_fbo)
    bool presentable;   // false: minimized or occluded, so submit must not swap
    bool gpu_sync, vsync, limiter;
    s32 interval;       // gl_set_swap_interval's (1 with vsync on, else unused)
    u64 swap_ns, sync_ns, pace_ns;
#ifdef _WIN32
    PfnDwmTiming dwm_timing;   // dwmapi's DwmGetCompositionTimingInfo (loaded at runtime: no import)
    s64 grid;                  // the frame limiter's last refresh boundary, in performance-counter ticks
#endif
} GlDevice;

static void gl_pre_window_setup(void)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
#ifdef __ANDROID__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
#endif
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
}

static SDL_WindowFlags gl_window_flags(void) { return SDL_WINDOW_OPENGL; }

static void gl_headless_hints(void)
{
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
}

static bool gl_set_offscreen(GfxDevice *gdev, u32 w, u32 h)
{
    GlDevice *dev = (GlDevice *)gdev;
    if (dev->off_fbo) {   // (again: a resized headless run, the --shell-nav "resize:" step; the old buffers go)
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glDeleteFramebuffers(1, &dev->off_fbo);
        glDeleteRenderbuffers(1, &dev->off_col);
        glDeleteRenderbuffers(1, &dev->off_dep);
        dev->off_fbo = dev->off_col = dev->off_dep = 0;
    }
    glGenFramebuffers(1, &dev->off_fbo);
    glGenRenderbuffers(1, &dev->off_col);
    glGenRenderbuffers(1, &dev->off_dep);
    glBindRenderbuffer(GL_RENDERBUFFER, dev->off_col);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGB8, (GLsizei)w, (GLsizei)h);   // no alpha, as the window's: destination alpha reads 1
    glBindRenderbuffer(GL_RENDERBUFFER, dev->off_dep);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (GLsizei)w, (GLsizei)h);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, dev->off_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, dev->off_col);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, dev->off_dep);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        SDL_Log("gfx: offscreen framebuffer %ux%u incomplete", w, h);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return false;
    }
    dev->off_w = w, dev->off_h = h;
    gfx_gl_screen_fbo = dev->off_fbo;
    return true;
}

static void gl_device_destroy(GfxDevice *gdev);
static void gl_set_vsync(GfxDevice *gdev, bool on);

static GfxDevice *gl_device_create(SDL_Window *win, bool vsync)
{
    GlDevice *dev = SDL_calloc(1, sizeof *dev);
    if (!dev) return NULL;
    dev->base.ops = &gfx_gl_ops;
    dev->win = win;
    dev->ctx = SDL_GL_CreateContext(win);
    if (!dev->ctx || !SDL_GL_MakeCurrent(win, dev->ctx) || !gl_api_load()) {
        SDL_Log("gfx: GL context failed: %s", SDL_GetError());
        gl_device_destroy(&dev->base);
        return NULL;
    }
    dev->limiter = true;
    {   // the mesh programs' compile thread (glcompile.h): a context sharing this one's objects, current on a hidden window of its own
        // macOS's GL takes the share group's lock for a link: the main context's uploads waited on the thread's links (420 ms frames in a
        // Brawl load, where its links take about 20 ms each on the main thread): off there unless $SM_GL_COMPILE_THREAD=1
        const char *t = SDL_getenv("SM_GL_COMPILE_THREAD");
#ifdef __APPLE__
        const bool off = !(t && t[0] == '1');
#else
        const bool off = t && t[0] == '0';
#endif
        SDL_Window *ww = off ? NULL : SDL_CreateWindow("smashengine gl compile", 1, 1, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
        SDL_GLContext wc = NULL;
        if (ww) {
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
            wc = SDL_GL_CreateContext(ww);
            SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
            SDL_GL_MakeCurrent(win, dev->ctx);
            if (!wc) SDL_Log("gfx: no shared GL context for the compile thread: %s", SDL_GetError()), SDL_DestroyWindow(ww), ww = NULL;
        }
        glc_set_context(ww, wc);
    }
#ifdef _WIN32
    HMODULE dwm = LoadLibraryA("dwmapi.dll");
    if (dwm) dev->dwm_timing = (PfnDwmTiming)(void *)GetProcAddress(dwm, "DwmGetCompositionTimingInfo");
#endif
    gl_set_vsync(&dev->base, vsync);
    return &dev->base;
}

static void gl_device_destroy(GfxDevice *gdev)
{
    GlDevice *dev = (GlDevice *)gdev;
    if (dev->off_fbo) {
        glDeleteFramebuffers(1, &dev->off_fbo);
        glDeleteRenderbuffers(1, &dev->off_col);
        glDeleteRenderbuffers(1, &dev->off_dep);
        gfx_gl_screen_fbo = 0;
    }
    glc_shutdown();   // (its thread and context first: they share this one's objects)
    if (dev->ctx) SDL_GL_DestroyContext(dev->ctx);
    SDL_free(dev);
}

static const char *gl_device_driver(GfxDevice *gdev)
{
    (void)gdev;
    const char *v = (const char *)glGetString(GL_VERSION);
    return v ? v : "gl (unknown version)";
}

static void gl_set_vsync(GfxDevice *gdev, bool on)
{
    GlDevice *dev = (GlDevice *)gdev;
    dev->vsync = on;
    dev->interval = 1;
    SDL_GL_SetSwapInterval(on ? 1 : 0);
}

static bool gl_set_swap_interval(GfxDevice *gdev, s32 n)
{
    GlDevice *dev = (GlDevice *)gdev;
    if (n < 1) n = 1;
    if (!dev->vsync) return n == 1;
    if (n == dev->interval) return true;
    if (!SDL_GL_SetSwapInterval(n)) {
        SDL_GL_SetSwapInterval(1);
        dev->interval = 1;
        return n == 1;
    }
    dev->interval = n;
    return true;
}

static void gl_set_frame_limiter(GfxDevice *gdev, bool on) { ((GlDevice *)gdev)->limiter = on; }

static void *gl_native_context(GfxDevice *gdev) { return ((GlDevice *)gdev)->ctx; }

static GfxFrameResult gl_frame_begin(GfxDevice *gdev, u32 *w, u32 *h)
{
    GlDevice *dev = (GlDevice *)gdev;
    if (dev->off_fbo) {   // headless: the offscreen framebuffer, never presented
        dev->presentable = false;
        glBindFramebuffer(GL_FRAMEBUFFER, dev->off_fbo);
        glViewport(0, 0, (GLsizei)dev->off_w, (GLsizei)dev->off_h);
        *w = dev->cur_w = dev->off_w, *h = dev->cur_h = dev->off_h;
        return GFX_FRAME_OK;
    }
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(dev->win, &pw, &ph);
    SDL_WindowFlags wf = SDL_GetWindowFlags(dev->win);
    // Swapping a fully occluded macOS window with vsync on blocks forever (the display link
    // stops), so occluded counts as not presentable (slosh gfx.c learned this the hard way).
    if (pw <= 0 || ph <= 0 || (wf & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED))) {
        dev->presentable = false;
        *w = *h = 0;
        return GFX_FRAME_SKIP;
    }
    dev->presentable = true;
    glViewport(0, 0, pw, ph);
    *w = dev->cur_w = (u32)pw;
    *h = dev->cur_h = (u32)ph;
    return GFX_FRAME_OK;
}

static void gl_clear(f32 r, f32 g, f32 b)
{
    glClearColor(r, g, b, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

#ifdef _WIN32
// Windows (FRONTEND §3.9, "Windows"): a borderless fullscreen GL window is composed by DWM, and the GL
// driver's swap doesn't wait for the display (an AMD driver ran 340 fps at swap interval 1). Waiting
// for the frame after the swap (glFinish) waits for DWM to take it, which is as good as DWM's clock:
// on a machine whose display gives Windows no vblank (a Boot Camp iMac), DWM composes on the 64 Hz
// system timer and that wait slipped a refresh four times a second. So the frame loop paces itself:
// after the swap, sleep to the next refresh boundary of a grid kept at the display's period and
// pulled towards DWM's vblank (an eighth of the phase error per frame: DWM's timestamps may be timer-
// coarse). A frame that is already late (a long frame, or a driver whose swap blocked to the vblank)
// starts at once on the boundary it reached.
static void pace_to_refresh(GlDevice *dev)
{
    s64 f = (s64)SDL_GetPerformanceFrequency(), now = (s64)SDL_GetPerformanceCounter();
    s64 per = 0, vb = 0;
    DWM_TIMING_INFO ti;
    memset(&ti, 0, sizeof ti);
    ti.cbSize = sizeof ti;
    if (dev->dwm_timing && dev->dwm_timing(NULL, &ti) == S_OK && ti.qpcRefreshPeriod > 0) {
        per = (s64)ti.qpcRefreshPeriod;
        vb = (s64)ti.qpcVBlank;
    } else {
        const SDL_DisplayMode *m = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(dev->win));
        f64 hz = m && m->refresh_rate > 1.0F ? (f64)m->refresh_rate : 60.0;
        per = (s64)((f64)f / hz);
    }
    if (per < f / 1000 || per > f / 10) return;   // not a plausible refresh period
    if (dev->interval > 1) per *= dev->interval;   // (a lower frame rate: every n-th refresh)
    if (!dev->grid || now - dev->grid > 8 * per) dev->grid = now - per;   // first frame, or after a stall
    if (vb) {
        s64 e = (vb - dev->grid) % per;
        if (e < 0) e += per;
        if (e > per / 2) e -= per;
        dev->grid += e / 8;
    }
    s64 next = dev->grid + per;
    if (now < next) {
        SDL_DelayPrecise((u64)((f64)(next - now) * 1e9 / (f64)f));
        dev->grid = next;
    } else {
        dev->grid = next + (now - next) / per * per;
    }
}
#endif

static void gl_frame_submit(GfxDevice *gdev)
{
    GlDevice *dev = (GlDevice *)gdev;
    dev->swap_ns = dev->sync_ns = dev->pace_ns = 0;
    if (!dev->presentable) return;
    u64 t0 = SDL_GetTicksNS();
    SDL_GL_SwapWindow(dev->win);
    u64 t1 = SDL_GetTicksNS();
    dev->swap_ns = t1 - t0;
#ifdef _WIN32
    // The GPU sync waits for the frame's own work (a fence), not for the compositor (see above).
    if (dev->gpu_sync) {
        GLsync fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        glClientWaitSync(fence, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000ull);
        glDeleteSync(fence);
    }
    u64 t2 = SDL_GetTicksNS();
    dev->sync_ns = dev->gpu_sync ? t2 - t1 : 0;
    if (dev->vsync && dev->limiter) {
        pace_to_refresh(dev);
        dev->pace_ns = SDL_GetTicksNS() - t2;
    }
#else
    if (dev->gpu_sync) glFinish();
    dev->sync_ns = dev->gpu_sync ? SDL_GetTicksNS() - t1 : 0;
#endif
}

static void gl_set_gpu_sync(GfxDevice *gdev, bool on) { ((GlDevice *)gdev)->gpu_sync = on; }

static void gl_last_submit(const GfxDevice *gdev, u64 *swap_ns, u64 *sync_ns)
{
    *swap_ns = ((const GlDevice *)gdev)->swap_ns;
    *sync_ns = ((const GlDevice *)gdev)->sync_ns;
}

static u64 gl_last_pace(const GfxDevice *gdev) { return ((const GlDevice *)gdev)->pace_ns; }

// Flip a w*h block of `bpp`-byte pixels bottom-up <-> top-down in place (GL rows are bottom-up).
static void flip_rows(void *pixels, u32 w, u32 h, size_t bpp)
{
    u8 *p = pixels, tmp[4096];
    size_t row = (size_t)w * bpp;
    for (u32 y = 0; y < h / 2; y++) {
        u8 *a = p + row * y, *b = p + row * (h - 1 - y);
        for (size_t o = 0; o < row; o += sizeof tmp) {
            size_t n = row - o < sizeof tmp ? row - o : sizeof tmp;
            memcpy(tmp, a + o, n);
            memcpy(a + o, b + o, n);
            memcpy(b + o, tmp, n);
        }
    }
}

static bool gl_read_pixels(GfxDevice *gdev, u32 w, u32 h, void *rgba)
{
    GlDevice *dev = (GlDevice *)gdev;
    if (!w || !h) return false;
    if (dev && dev->off_fbo) glBindFramebuffer(GL_READ_FRAMEBUFFER, dev->off_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)w, (GLsizei)h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    flip_rows(rgba, w, h, 4);
    return glGetError() == GL_NO_ERROR;
}

// ---- targets and passes (FBOs) -----------------------------------------------------------------------

static GfxTarget *gl_target_create(GfxDevice *gdev, u32 w, u32 h, GfxFormat fmt, bool depth)
{
    (void)gdev;
    GfxTarget *t = SDL_calloc(1, sizeof *t);
    if (!t) return NULL;
    t->w = w, t->h = h, t->fmt = fmt;
    GLint ifmt = fmt == GFX_FMT_RGBA32F ? GL_RGBA32F : fmt == GFX_FMT_RGBA16F ? GL_RGBA16F : GL_RGBA8;
    GLenum type = fmt == GFX_FMT_RGBA32F ? GL_FLOAT : fmt == GFX_FMT_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    glGenTextures(1, &t->col);
    glBindTexture(GL_TEXTURE_2D, t->col);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &t->fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->col, 0);
    if (depth) {
        glGenRenderbuffers(1, &t->dep);
        glBindRenderbuffer(GL_RENDERBUFFER, t->dep);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, (GLsizei)w, (GLsizei)h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->dep);
    }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, gfx_gl_screen_fbo);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        SDL_Log("gfx: target %ux%u (format %d) incomplete", w, h, (int)fmt);
        glDeleteFramebuffers(1, &t->fbo);
        glDeleteTextures(1, &t->col);
        if (t->dep) glDeleteRenderbuffers(1, &t->dep);
        SDL_free(t);
        return NULL;
    }
    return t;
}

static void gl_target_destroy(GfxDevice *gdev, GfxTarget *t)
{
    (void)gdev;
    glDeleteFramebuffers(1, &t->fbo);
    glDeleteTextures(1, &t->col);
    if (t->dep) glDeleteRenderbuffers(1, &t->dep);
    SDL_free(t);
}

static GfxTarget *gl_screen_target(GfxDevice *gdev)
{
    GlDevice *dev = (GlDevice *)gdev;
    dev->screen.w = dev->cur_w, dev->screen.h = dev->cur_h;
    dev->screen.fmt = GFX_FMT_RGBA8;
    dev->screen.fbo = gfx_gl_screen_fbo;
    dev->screen.dep = 1;   // (the window's framebuffer has depth; never deleted: the screen isn't destroyed)
    return &dev->screen;
}

static void gl_target_size(const GfxTarget *t, u32 *w, u32 *h)
{
    *w = t->w, *h = t->h;
}

static bool gl_target_read(GfxDevice *gdev, GfxTarget *t, void *dst)
{
    (void)gdev;
    size_t bpp = t->fmt == GFX_FMT_RGBA32F ? 16 : t->fmt == GFX_FMT_RGBA16F ? 8 : 4;
    GLenum type = t->fmt == GFX_FMT_RGBA32F ? GL_FLOAT : t->fmt == GFX_FMT_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, (GLsizei)t->w, (GLsizei)t->h, GL_RGBA, type, dst);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, gfx_gl_screen_fbo);
    flip_rows(dst, t->w, t->h, bpp);
    return glGetError() == GL_NO_ERROR;
}

static bool gl_pass_begin(GfxDevice *gdev, const GfxPassDesc *pd)
{
    GfxTarget *t = pd->target ? pd->target : gl_screen_target(gdev);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glViewport(0, 0, (GLsizei)t->w, (GLsizei)t->h);
    // (the screen was cleared by gfx_clear already: its LOAD keeps that)
    GLbitfield bits = 0;
    if (pd->color_load == GFX_LOAD_CLEAR) {
        glClearColor(pd->clear_color[0], pd->clear_color[1], pd->clear_color[2], pd->clear_color[3]);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if (pd->depth_load == GFX_LOAD_CLEAR && t->dep && !pd->no_depth) {
        glDepthMask(GL_TRUE);
        glClearDepth((GLdouble)pd->clear_depth);
        bits |= GL_DEPTH_BUFFER_BIT;
    }
    if (bits) glClear(bits);
    return true;
}

static void gl_pass_end(GfxDevice *gdev)
{
    (void)gdev;
    glBindFramebuffer(GL_FRAMEBUFFER, gfx_gl_screen_fbo);
}

const GfxBackendOps gfx_gl_ops = {
    "gl",
    gl_pre_window_setup,
    gl_window_flags,
    gl_headless_hints,
    gl_device_create,
    gl_clear,
    gl_device_destroy,
    gl_device_driver,
    gl_set_offscreen,
    gl_set_vsync,
    gl_native_context,
    gl_frame_begin,
    gl_frame_submit,
    gl_set_gpu_sync,
    gl_set_frame_limiter,
    gl_last_submit,
    gl_last_pace,
    gl_read_pixels,
    gl_target_create,
    gl_target_destroy,
    gl_screen_target,
    gl_target_size,
    gl_target_read,
    gl_pass_begin,
    gl_pass_end,
    gl_set_swap_interval,
};

GLuint gfx_gl_shader(const char *src, GLenum stage, const char *what)
{
    const char *parts[3] = { GFX_GLSL_PRELUDE, stage == GL_VERTEX_SHADER ? "#define VERTEX 1\n" : "#define FRAGMENT 1\n", src };
    GLuint s = glCreateShader(stage);
    glShaderSource(s, 3, parts, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetShaderInfoLog(s, (GLsizei)sizeof log, &n, log);
        SDL_Log("%s: %s shader compile failed: %.*s", what, stage == GL_VERTEX_SHADER ? "vertex" : "fragment", (int)n, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint gfx_gl_program(const char *src, const char *what)
{
    GLuint vs = gfx_gl_shader(src, GL_VERTEX_SHADER, what), fs = gfx_gl_shader(src, GL_FRAGMENT_SHADER, what);
    GLuint p = vs && fs ? gfx_gl_link(vs, fs, what) : 0;
    if (vs) glDeleteShader(vs);
    if (fs) glDeleteShader(fs);
    return p;
}

GLuint gfx_gl_link(GLuint vs, GLuint fs, const char *what)
{
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDetachShader(p, vs);
    glDetachShader(p, fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        GLsizei n = 0;
        glGetProgramInfoLog(p, (GLsizei)sizeof log, &n, log);
        SDL_Log("%s: program link failed: %.*s", what, (int)n, log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

void gfx_gl_overlay_state(void)
{
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBlendEquation(GL_FUNC_ADD);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
}
