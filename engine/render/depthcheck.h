#pragma once
#ifdef __ANDROID__
#define DEPTHCHECK(d, v) do { \
    static int n; \
    GLint fb = 0, bits = 0; \
    if (!(v)->no_depth && n < 12) { \
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &fb); \
        glGetIntegerv(GL_DEPTH_BITS, &bits); \
        n++; \
        SDL_Log("depthcheck: framebuffer %d, depth bits %d, ztest %d", fb, bits, ((d)->flags & RM_ZTEST) != 0); \
    } \
} while (0)
#else
#define DEPTHCHECK(d, v) ((void)0)
#endif
