/*
 * a30_present.c -- Miyoo A30 rotated presentation.
 *
 * The A30 panel is physically 480x640 and is mounted rotated; the stock
 * SDL2 build does not correct that for OpenGL ES windows.  The game itself
 * wants a 640x480 landscape framebuffer, so render the game into an
 * offscreen FBO and rotate it onto the real window in swapBuffers().
 *
 * A30_ROTATE=0|90|180|270   (default 90, matching the existing A30 ports)
 * A30_FLIP_X=0|1            (default 0)
 * A30_FLIP_Y=0|1            (default 0)
 * A30_PANEL_W / A30_PANEL_H override the detected physical size.
 * A30_FILTER=nearest|linear (default nearest)
 */

#define GL_GLEXT_PROTOTYPES 1
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <SDL2/SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a30_present.h"

#ifndef GL_DEPTH24_STENCIL8_OES
#define GL_DEPTH24_STENCIL8_OES 0x88F0
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#endif

#define GAME_W 640
#define GAME_H 480

static GLuint s_fbo;
static GLuint s_colorTex;
static GLuint s_depthRb;
static GLuint s_prog;
static GLuint s_posAttr;
static GLuint s_texUni;
static GLuint s_rotUni;
static GLuint s_flipUni;
static GLuint s_presentVao;
static int s_hasVao;

static int s_inited;
static int s_bypass;
static int s_rotation = 270;
static int s_flipX, s_flipY;
static int s_panelW = 480, s_panelH = 640;
static int s_linear;

static const float s_quad[] = {
    -1.0f, -1.0f,
     1.0f, -1.0f,
    -1.0f,  1.0f,
     1.0f,  1.0f,
};

static const char *s_vs =
    "attribute vec2 aPos;\n"
    "varying vec2 vUV;\n"
    "uniform int uRot;\n"
    "uniform vec2 uFlip;\n"
    "void main() {\n"
    "  vec2 s = aPos * 0.5 + 0.5;\n"
    "  vec2 uv;\n"
    "  if (uRot == 90)       uv = vec2(s.y, 1.0 - s.x);\n"
    "  else if (uRot == 180) uv = vec2(1.0 - s.x, 1.0 - s.y);\n"
    "  else if (uRot == 270) uv = vec2(1.0 - s.y, s.x);\n"
    "  else                  uv = s;\n"
    "  uv.x = uFlip.x != 0.0 ? 1.0 - uv.x : uv.x;\n"
    "  uv.y = uFlip.y != 0.0 ? 1.0 - uv.y : uv.y;\n"
    "  vUV = uv;\n"
    "  gl_Position = vec4(aPos, 0.0, 1.0);\n"
    "}\n";

static const char *s_fs =
    "precision mediump float;\n"
    "varying vec2 vUV;\n"
    "uniform sampler2D uTex;\n"
    "void main() {\n"
    "  vec4 c = texture2D(uTex, vUV);\n"
    "  /* The A30 display path honours framebuffer alpha: any game pixel with\n"
    "     alpha < 1 would show through the panel.  Make the picture opaque. */\n"
    "  gl_FragColor = vec4(c.rgb, 1.0);\n"
    "}\n";

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = {0};
        glGetShaderInfoLog(s, sizeof(log) - 1, NULL, log);
        fprintf(stderr, "a30_present: shader compile failed: %s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static int build_program(void) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, s_vs);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, s_fs);
    if (!vs || !fs) return 0;

    s_prog = glCreateProgram();
    glAttachShader(s_prog, vs);
    glAttachShader(s_prog, fs);
    glBindAttribLocation(s_prog, 0, "aPos");
    glLinkProgram(s_prog);
    glDeleteShader(vs);
    glDeleteShader(fs);

    GLint ok = 0;
    glGetProgramiv(s_prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = {0};
        glGetProgramInfoLog(s_prog, sizeof(log) - 1, NULL, log);
        fprintf(stderr, "a30_present: program link failed: %s\n", log);
        glDeleteProgram(s_prog);
        s_prog = 0;
        return 0;
    }

    s_posAttr = (GLuint)glGetAttribLocation(s_prog, "aPos");
    s_texUni = glGetUniformLocation(s_prog, "uTex");
    s_rotUni = glGetUniformLocation(s_prog, "uRot");
    s_flipUni = glGetUniformLocation(s_prog, "uFlip");
    fprintf(stderr, "a30_present: aPos=%u uTex=%d uRot=%d uFlip=%d\n",
            s_posAttr, s_texUni, s_rotUni, s_flipUni);
    return 1;
}

static void setup_present_vao(void) {
    const char *ext = (const char *)glGetString(GL_EXTENSIONS);
    s_hasVao = ext && strstr(ext, "GL_OES_vertex_array_object") != NULL;
    if (!s_hasVao) return;

    glGenVertexArraysOES(1, &s_presentVao);
    if (!s_presentVao) { s_hasVao = 0; return; }
    glBindVertexArrayOES(s_presentVao);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(s_posAttr);
    glVertexAttribPointer(s_posAttr, 2, GL_FLOAT, GL_FALSE, 0, s_quad);
    glBindVertexArrayOES(0);
    fprintf(stderr, "a30_present: using OES vertex array object\n");
}

static int env_int(const char *name, int def) {
    const char *v = getenv(name);
    if (!v || !*v) return def;
    return atoi(v);
}

static int normalize_rotation(int rot) {
    rot %= 360;
    if (rot < 0) rot += 360;
    if (rot == 45 || rot == 135 || rot == 225 || rot == 315) rot = 270;
    return rot;
}

void a30_present_panel_size(int *w, int *h) {
    int rot = normalize_rotation(env_int("A30_ROTATE", 90));
    int pw = (rot == 90 || rot == 270) ? 480 : 640;
    int ph = (rot == 90 || rot == 270) ? 640 : 480;
    pw = env_int("A30_PANEL_W", pw);
    ph = env_int("A30_PANEL_H", ph);
    if (w) *w = pw;
    if (h) *h = ph;
}

#ifndef GL_STENCIL_INDEX8
#define GL_STENCIL_INDEX8 0x8D48
#endif

static GLuint s_stencilRb;

static int create_target(void) {
    const char *depthDesc = "none";

    fprintf(stderr, "a30_present: GL_VERSION=%s GL_RENDERER=%s\n",
            (const char *)glGetString(GL_VERSION),
            (const char *)glGetString(GL_RENDERER));

    glGenTextures(1, &s_colorTex);
    glBindTexture(GL_TEXTURE_2D, s_colorTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GAME_W, GAME_H, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    s_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER,
                    s_linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenFramebuffers(1, &s_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, s_colorTex, 0);

    while (glGetError() != GL_NO_ERROR) {}

    /* Mali-400: use SEPARATE depth and stencil attachments.  A packed
     * DEPTH24_STENCIL8_OES FBO reports complete on this driver but renders
     * every model see-through, so never use it.  The game's depth sorting wants
     * 24-bit depth; fall back to depth16 only if the driver rejects it. */
    glGenRenderbuffers(1, &s_depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, s_depthRb);
    int want24 = env_int("A30_DEPTH24", 1) != 0;
    int got24 = 0;
    if (want24) {
        glRenderbufferStorage(GL_RENDERBUFFER, 0x81A6 /* GL_DEPTH_COMPONENT24_OES */,
                              GAME_W, GAME_H);
        if (glGetError() != GL_NO_ERROR) {
            while (glGetError() != GL_NO_ERROR) {}
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, GAME_W, GAME_H);
            depthDesc = "depth16";
        } else {
            depthDesc = "depth24";
            got24 = 1;
        }
    } else {
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, GAME_W, GAME_H);
        depthDesc = "depth16";
    }
    if (glGetError() != GL_NO_ERROR) {
        fprintf(stderr, "a30_present: no usable depth renderbuffer\n");
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return 0;
    }
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, s_depthRb);
    glGenRenderbuffers(1, &s_stencilRb);
    glBindRenderbuffer(GL_RENDERBUFFER, s_stencilRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, GAME_W, GAME_H);
    if (glGetError() == GL_NO_ERROR) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, s_stencilRb);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
            depthDesc = got24 ? "depth24+stencil8" : "depth16+stencil8";
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, 0);
        depthDesc = got24 ? "depth24" : "depth16";
    }
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        fprintf(stderr, "a30_present: offscreen FBO incomplete: 0x%04x\n", status);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return 0;
    }

    fprintf(stderr, "a30_present: %dx%d offscreen, %dx%d panel, rot %d, %s%s%s, %s\n",
            GAME_W, GAME_H, s_panelW, s_panelH, s_rotation, depthDesc,
            s_flipX ? " flipX" : "", s_flipY ? " flipY" : "",
            s_linear ? "linear" : "nearest");
    return 1;
}

int a30_present_init(SDL_Window *window) {
    if (s_inited) return 1;

    s_rotation = normalize_rotation(env_int("A30_ROTATE", 90));
    s_flipX = env_int("A30_FLIP_X", 0) != 0;
    s_flipY = env_int("A30_FLIP_Y", 0) != 0;
    const char *filter = getenv("A30_FILTER");
    s_linear = filter && strcmp(filter, "linear") == 0;

    a30_present_panel_size(&s_panelW, &s_panelH);
    if (window) {
        int dw = 0, dh = 0;
        SDL_GL_GetDrawableSize(window, &dw, &dh);
        const int wantPortrait = (s_rotation == 90 || s_rotation == 270);
        if (dw > 0 && dh > 0) {
            /* Some A30 SDL builds report the logical 640x480 drawable even
             * though the window is the physical 480x640 panel.  Only accept
             * a drawable whose orientation matches the requested rotation. */
            if ((wantPortrait && dh >= dw) || (!wantPortrait && dw >= dh)) {
                s_panelW = dw;
                s_panelH = dh;
            } else {
                fprintf(stderr, "a30_present: drawable %dx%d does not match rotation %d; using %dx%d\n",
                        dw, dh, s_rotation, s_panelW, s_panelH);
            }
        }
    }

    if (!build_program()) return 0;
    setup_present_vao();
    if (!create_target()) return 0;

    /* Leave the game bound to the offscreen target from the first frame. */
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glViewport(0, 0, GAME_W, GAME_H);
    s_inited = 1;
    return 1;
}

void a30_present_bind_framebuffer(unsigned int target, unsigned int fbo) {
    if (!s_inited || s_bypass || target != GL_FRAMEBUFFER || fbo != 0) {
        glBindFramebuffer(target, fbo);
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, s_fbo);
    glViewport(0, 0, GAME_W, GAME_H);
}

void a30_present_frame(void) {
    static int dbg_frames;
    int dbg = getenv("A30_PRESENT_DEBUG") &&
              (++dbg_frames == 1 || dbg_frames == 2 || dbg_frames == 5 ||
               dbg_frames == 100 || dbg_frames == 500 || dbg_frames == 1000);
    if (!s_inited || !s_prog) return;

    /* Save the small amount of state the game may not reset next frame. */
    GLint prevFbo = 0, prevProg = 0, prevViewport[4] = {0, 0, 0, 0};
    GLint prevActive = GL_TEXTURE0, prevTex = 0, prevBuf = 0, prevVao = 0;
    GLboolean prevBlend = glIsEnabled(GL_BLEND);
    GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
    GLboolean prevStencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean prevCull = glIsEnabled(GL_CULL_FACE);
    GLboolean colorMask[4] = {GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE};
    GLboolean depthMask = GL_TRUE;

    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_VIEWPORT, prevViewport);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuf);
    if (s_hasVao) glGetIntegerv(GL_VERTEX_ARRAY_BINDING_OES, &prevVao);
    glGetBooleanv(GL_COLOR_WRITEMASK, colorMask);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depthMask);

    if (dbg) {
        static const int pts[][2] = {{320, 240}, {100, 100}, {540, 380}, {20, 20}};
        unsigned char px[4][4] = {{0}};
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        for (int i = 0; i < 4; i++)
            glReadPixels(pts[i][0], pts[i][1], 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px[i]);
        fprintf(stderr, "present #%d pre fb=%u status=0x%04x vp=%d,%d,%d,%d "
                        "px0=%u,%u,%u,%u px1=%u,%u,%u,%u px2=%u,%u,%u,%u px3=%u,%u,%u,%u err=0x%x\n",
                dbg_frames, s_fbo, st, vp[0], vp[1], vp[2], vp[3],
                px[0][0], px[0][1], px[0][2], px[0][3],
                px[1][0], px[1][1], px[1][2], px[1][3],
                px[2][0], px[2][1], px[2][2], px[2][3],
                px[3][0], px[3][1], px[3][2], px[3][3], glGetError());
        fflush(stderr);
    }

    s_bypass = 1;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, s_panelW, s_panelH);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_FALSE);

    glUseProgram(s_prog);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s_colorTex);
    glUniform1i(s_texUni, 0);
    glUniform1i(s_rotUni, s_rotation);
    glUniform2f(s_flipUni, s_flipX ? 1.0f : 0.0f, s_flipY ? 1.0f : 0.0f);
    /* Client-side array: simplest path on Mali's ES2 driver.  Bind the
     * default VAO first so we never rewrite a VAO owned by the game. */
    if (s_hasVao) glBindVertexArrayOES(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glEnableVertexAttribArray(s_posAttr);
    glVertexAttribPointer(s_posAttr, 2, GL_FLOAT, GL_FALSE, 0, s_quad);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glDisableVertexAttribArray(s_posAttr);
    if (s_hasVao) glBindVertexArrayOES((GLuint)prevVao);

    if (dbg) {
        unsigned char px[4] = {0, 0, 0, 0};
        glReadPixels(s_panelW / 2, s_panelH / 2, 1, 1,
                     GL_RGBA, GL_UNSIGNED_BYTE, px);
        fprintf(stderr, "present #%d post px=%u,%u,%u,%u err=0x%x\n",
                dbg_frames, px[0], px[1], px[2], px[3], glGetError());
        fflush(stderr);
    }

    /* Hand the game its offscreen target back, so a frame that starts
     * drawing before binding a framebuffer still lands there. */
    glBindFramebuffer(GL_FRAMEBUFFER, prevFbo ? (GLuint)prevFbo : s_fbo);
    glViewport(0, 0, GAME_W, GAME_H);

    /* Restore the rest of the state. */
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)prevBuf);
    glActiveTexture((GLenum)prevActive);
    glBindTexture(GL_TEXTURE_2D, (GLuint)prevTex);
    glUseProgram((GLuint)prevProg);
    glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    glColorMask(colorMask[0], colorMask[1], colorMask[2], colorMask[3]);
    glDepthMask(depthMask);
    if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (prevStencil) glEnable(GL_STENCIL_TEST); else glDisable(GL_STENCIL_TEST);
    if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
    if (prevCull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    s_bypass = 0;
}

void a30_present_shutdown(void) {
    if (s_fbo) glDeleteFramebuffers(1, &s_fbo);
    if (s_depthRb) glDeleteRenderbuffers(1, &s_depthRb);
    if (s_stencilRb) glDeleteRenderbuffers(1, &s_stencilRb);
    if (s_colorTex) glDeleteTextures(1, &s_colorTex);
    if (s_prog) glDeleteProgram(s_prog);
    if (s_presentVao) glDeleteVertexArraysOES(1, &s_presentVao);
    s_fbo = s_depthRb = s_stencilRb = s_colorTex = s_prog = s_presentVao = 0;
    s_hasVao = 0;
    s_inited = 0;
}
