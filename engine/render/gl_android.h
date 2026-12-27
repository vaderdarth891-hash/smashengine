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
