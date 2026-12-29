/* gl_thunks.c -- soft-float ABI bridges for GL and libm imports.
 *
 * The game is armeabi-v7a soft-float: float/double arguments (and returns)
 * are passed in the general-purpose registers.  The host and the system
 * libGLESv2/libm are hard-float (AAPCS-VFP), using s0-s15 / d0-d7.  Each
 * function below is built with the base PCS (pcs("aapcs")) so it reads the
 * game's registers and then calls the hard-float implementation normally.
 *
 * Only imports that actually take or return a float by value need this:
 * six GL entry points, and the libm functions listed in imports_a30.c.
 * Everything else in GL is int/pointer and is bound directly.
 */
#include <math.h>
#include <stddef.h>
#include <stdlib.h>

#include <GLES2/gl2.h>

#include "a30.h"
#include "es1_proto.h"
#include "gl_thunks.h"

#define SOFTFP __attribute__((pcs("aapcs")))

/* ── libm: float args, or a double return, travel in core registers ─────── */

SOFTFP float rcr_acosf(float x) { return acosf(x); }
SOFTFP float rcr_asinf(float x) { return asinf(x); }
SOFTFP float rcr_atan2f(float y, float x) { return atan2f(y, x); }
SOFTFP float rcr_ceilf(float x) { return ceilf(x); }
SOFTFP float rcr_cosf(float x) { return cosf(x); }
SOFTFP float rcr_floorf(float x) { return floorf(x); }
SOFTFP float rcr_logf(float x) { return logf(x); }
SOFTFP float rcr_powf(float x, float y) { return powf(x, y); }
SOFTFP float rcr_sinf(float x) { return sinf(x); }
SOFTFP float rcr_sqrtf(float x) { return sqrtf(x); }

SOFTFP double rcr_acos(double x) { return acos(x); }
SOFTFP double rcr_atan2(double y, double x) { return atan2(y, x); }
SOFTFP double rcr_ceil(double x) { return ceil(x); }
SOFTFP double rcr_cos(double x) { return cos(x); }
SOFTFP double rcr_modf(double x, double *ip) { return modf(x, ip); }
SOFTFP double rcr_pow(double x, double y) { return pow(x, y); }
SOFTFP double rcr_sin(double x) { return sin(x); }
SOFTFP double rcr_sqrt(double x) { return sqrt(x); }
SOFTFP double rcr_strtod(const char *s, char **end) { return strtod(s, end); }

/* ── GL: the six float-by-value entry points ────────────────────────────── */

SOFTFP void rcr_gl_clear_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  glClearColor(r, g, b, a);
}

SOFTFP void rcr_gl_clear_depthf(GLfloat d) { glClearDepthf(d); }

SOFTFP void rcr_gl_polygon_offset(GLfloat factor, GLfloat units) {
  glPolygonOffset(factor, units);
}

SOFTFP void rcr_gl_uniform1f(GLint location, GLfloat v0) {
  glUniform1f(location, v0);
}

SOFTFP void rcr_gl_uniform2f(GLint location, GLfloat v0, GLfloat v1) {
  glUniform2f(location, v0, v1);
}

SOFTFP void rcr_gl_uniform3f(GLint location, GLfloat v0, GLfloat v1,
                             GLfloat v2) {
  glUniform3f(location, v0, v1, v2);
}

/* ── Frame target ───────────────────────────────────────────────────────── */

/* The GL layer (EGL context, FBO) is owned by rcr_gl.c / a30_present.c; this
 * is the hook the import table needs.  Nothing to do up front. */
void rcr_gl_init(void) {}

/* The engine thinks it draws to the default framebuffer; redirect that to
 * the offscreen 640x480 target that a30_present_frame() rotates onto the
 * physical panel.  Non-zero FBOs (the game's own render targets) pass
 * through untouched. */
void rcr_gl_bind_framebuffer(unsigned target, unsigned fbo) {
  a30_present_bind_framebuffer(target, fbo);
}

/* ── Loading-screen draw skip ───────────────────────────────────────────── */

int a30_loading_skip;

void rcr_gl_clear(GLbitfield mask) {
  if (!a30_loading_skip)
    glClear(mask);
}

void rcr_gl_draw_arrays(GLenum mode, GLint first, GLsizei count) {
  if (!a30_loading_skip)
    glDrawArrays(mode, first, count);
}

/* ── RCR additions (2026-12-20): libm set from libRCRDX.so's UND table ──── */

SOFTFP float rcr_tanf(float x) { return tanf(x); }

SOFTFP double rcr_asin(double x) { return asin(x); }
SOFTFP double rcr_atan(double x) { return atan(x); }
SOFTFP double rcr_exp(double x) { return exp(x); }
SOFTFP double rcr_floor(double x) { return floor(x); }
SOFTFP double rcr_ldexp(double x, int e) { return ldexp(x, e); }
SOFTFP double rcr_log_d(double x) { return log(x); }
SOFTFP double rcr_scalbn(double x, int e) { return scalbn(x, e); }
SOFTFP double rcr_tan(double x) { return tan(x); }

/* ── RCR additions: GL entry points that take floats by value ───────────── */

SOFTFP void rcr_gl_color4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  glColor4f(r, g, b, a);
}

SOFTFP void rcr_gl_orthof(GLfloat l, GLfloat r, GLfloat b, GLfloat t,
                          GLfloat n, GLfloat f) {
  glOrthof(l, r, b, t, n, f);
}

SOFTFP void rcr_gl_rotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) {
  glRotatef(angle, x, y, z);
}

SOFTFP void rcr_gl_translatef(GLfloat x, GLfloat y, GLfloat z) {
  glTranslatef(x, y, z);
}

SOFTFP void rcr_gl_uniform4f(GLint location, GLfloat x, GLfloat y, GLfloat z,
                             GLfloat w) {
  glUniform4f(location, x, y, z, w);
}

/* The OES alias of glBindFramebuffer goes to the same present redirect. */
void rcr_gl_bind_framebuffer_oes(unsigned target, unsigned fbo) {
  rcr_gl_bind_framebuffer(target, fbo);
}
