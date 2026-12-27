#pragma once
#define GL_TIME_ELAPSED 0x88BF
#define GL_TIMESTAMP 0x8E28
#define GL_TEXTURE_LOD_BIAS 0x8501
typedef double GLdouble;
#define glClearDepth(d) glClearDepthf((GLfloat)(d))
#define glDepthRange(n, f) glDepthRangef((GLfloat)(n), (GLfloat)(f))
#define glQueryCounter(id, target) ((void)0)
static inline void glGetQueryObjectiv(GLuint id, GLenum p, GLint *v) {
    GLuint u = 0; glGetQueryObjectuiv(id, p, &u); *v = (GLint)u;
}
static inline void glGetQueryObjectui64v(GLuint id, GLenum p, GLuint64 *v) {
    GLuint u = 0; glGetQueryObjectuiv(id, p, &u); *v = u;
}
static inline void glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, void *px) {
    GLint tex = 0, old = 0, w = 0, h = 0;
    GLuint fb = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old);
    glGetTexLevelParameteriv(target, level, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(target, level, GL_TEXTURE_HEIGHT, &h);
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fb);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, (GLuint)tex, level);
    glReadPixels(0, 0, w, h, format, type, px);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)old);
    glDeleteFramebuffers(1, &fb);
}
