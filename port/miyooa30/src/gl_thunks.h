/* gl_thunks.h -- soft-float ABI bridges for the float-taking GL entry points.
 *
 * librcrdx.so is armeabi-v7a soft-float: float arguments and return
 * values travel in the general-purpose registers.  This host and the system
 * libGLESv2 are hard-float (s0-s15 / d0-d7).  gl_thunks.c defines one
 * pcs("aapcs") wrapper per such GL import; imports_a30.c binds the import to
 * it.  Everything else in GL is int/pointer and needs no bridge.
 */
#ifndef RCR_GL_THUNKS_H
#define RCR_GL_THUNKS_H

#include <GLES2/gl2.h>

#ifndef RCR_SOFTFP
#define RCR_SOFTFP __attribute__((pcs("aapcs")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* a30.h declares these; repeated here so a user of the wrappers sees the
 * correct (soft-float) calling convention. */
void rcr_gl_init(void);
void rcr_gl_bind_framebuffer(unsigned target, unsigned fbo);

RCR_SOFTFP void rcr_gl_clear_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
RCR_SOFTFP void rcr_gl_clear_depthf(GLfloat d);
RCR_SOFTFP void rcr_gl_polygon_offset(GLfloat factor, GLfloat units);
RCR_SOFTFP void rcr_gl_uniform1f(GLint location, GLfloat v0);
RCR_SOFTFP void rcr_gl_uniform2f(GLint location, GLfloat v0, GLfloat v1);
RCR_SOFTFP void rcr_gl_uniform3f(GLint location, GLfloat v0, GLfloat v1,
                                 GLfloat v2);

#ifdef __cplusplus
}
#endif

#endif /* RCR_GL_THUNKS_H */

/* Set while the engine is loading a stage; draw/clear submission is skipped so
 * the loader keeps the CPU (the last presented frame stays on screen). */
extern int a30_loading_skip;
void rcr_gl_clear(GLbitfield mask);
void rcr_gl_draw_arrays(GLenum mode, GLint first, GLsizei count);

/* ── RCR additions (libm + GL floats taken by value) ────────────────────── */
RCR_SOFTFP float rcr_tanf(float x);
RCR_SOFTFP double rcr_asin(double x);
RCR_SOFTFP double rcr_atan(double x);
RCR_SOFTFP double rcr_exp(double x);
RCR_SOFTFP double rcr_floor(double x);
RCR_SOFTFP double rcr_ldexp(double x, int e);
RCR_SOFTFP double rcr_log_d(double x);
RCR_SOFTFP double rcr_scalbn(double x, int e);
RCR_SOFTFP double rcr_tan(double x);

RCR_SOFTFP void rcr_gl_color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
RCR_SOFTFP void rcr_gl_orthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t,
                          GLfloat n, GLfloat f);
RCR_SOFTFP void rcr_gl_rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z);
RCR_SOFTFP void rcr_gl_translatef(GLfloat x, GLfloat y, GLfloat z);
RCR_SOFTFP void rcr_gl_uniform4f(GLint location, GLfloat x, GLfloat y, GLfloat z,
                             GLfloat w);
void rcr_gl_bind_framebuffer_oes(unsigned target, unsigned fbo);
