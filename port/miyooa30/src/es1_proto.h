/* es1_proto.h -- prototypes for the OpenGL ES 1.x fixed-function and OES
 * entry points libRCRDX.so imports.
 *
 * The device driver (libMali.so, reached through libGLESv2.so.2) exports
 * every one of them -- verified with nm -D against the A30 rootfs on
 * 2026-12-20 -- but neither GLES2/gl2.h nor the vendored gl2ext.h declares
 * them. Duplicate identical prototypes are legal C, so including this
 * header alongside gl2.h is safe even if a future header adds one.
 */
#ifndef RCR_ES1_PROTO_H
#define RCR_ES1_PROTO_H

#include <GLES2/gl2.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ES 1.0 fixed-function state (the engine's sprite path). */
GL_APICALL void GL_APIENTRY glMatrixMode(GLenum mode);
GL_APICALL void GL_APIENTRY glLoadIdentity(void);
GL_APICALL void GL_APIENTRY glPushMatrix(void);
GL_APICALL void GL_APIENTRY glPopMatrix(void);
GL_APICALL void GL_APIENTRY glVertexPointer(GLint size, GLenum type,
                                            GLsizei stride,
                                            const GLvoid *ptr);
GL_APICALL void GL_APIENTRY glTexCoordPointer(GLint size, GLenum type,
                                              GLsizei stride,
                                              const GLvoid *ptr);
GL_APICALL void GL_APIENTRY glEnableClientState(GLenum cap);
GL_APICALL void GL_APIENTRY glDisableClientState(GLenum cap);
GL_APICALL void GL_APIENTRY glTexEnvf(GLenum target, GLenum pname,
                                      GLfloat param);

/* ES 1.0 float entry points (bridged through gl_thunks.c). */
GL_APICALL void GL_APIENTRY glOrthof(GLfloat l, GLfloat r, GLfloat b,
                                     GLfloat t, GLfloat n, GLfloat f);
GL_APICALL void GL_APIENTRY glRotatef(GLfloat angle, GLfloat x, GLfloat y,
                                      GLfloat z);
GL_APICALL void GL_APIENTRY glTranslatef(GLfloat x, GLfloat y, GLfloat z);
GL_APICALL void GL_APIENTRY glColor4f(GLfloat red, GLfloat green,
                                      GLfloat blue, GLfloat alpha);

/* OES aliases of ES 2.0 framebuffer functions + draw-texture. */
GL_APICALL void GL_APIENTRY glBindFramebufferOES(GLenum target, GLuint framebuffer);
GL_APICALL void GL_APIENTRY glGenFramebuffersOES(GLsizei n, GLuint *ids);
GL_APICALL void GL_APIENTRY glDeleteFramebuffersOES(GLsizei n,
                                                    const GLuint *ids);
GL_APICALL GLenum GL_APIENTRY glCheckFramebufferStatusOES(GLenum target);
GL_APICALL void GL_APIENTRY glBlendFuncSeparateOES(GLenum sfactorRGB,
                                                   GLenum dfactorRGB,
                                                   GLenum sfactorAlpha,
                                                   GLenum dfactorAlpha);
GL_APICALL void GL_APIENTRY glFramebufferTexture2DOES(GLenum target,
                                                      GLenum attachment,
                                                      GLenum textarget,
                                                      GLuint texture,
                                                      GLint level);
GL_APICALL void GL_APIENTRY glDrawTexfOES(GLfixed x, GLfixed y, GLfixed z);

#ifdef __cplusplus
}
#endif

#endif /* RCR_ES1_PROTO_H */