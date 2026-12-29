/* rcr_gl.c -- the EGL side of the game's JetsetradioView, on SDL2.
 *
 * libjetsetradio.so imports no egl* at all: SEGA's Android build let the
 * engine's GLSurfaceView (JetsetradioView + its Renderer) own EGL, and the
 * engine only ever draws with libGLESv2. Its CVideoAndroid builds the
 * shaders, the buffers and the textures itself, straight on the context Java
 * made.
 *
 * On the A30 the "Java" side is the host: main.c creates an SDL window and
 * owns EGL, so this file only has to keep that context current and hand each
 * finished frame to a30_present (which rotates the 640x480 picture onto the
 * panel) and SDL_GL_SwapWindow.
 */
#include <pthread.h>

#include "a30.h"
#include "a30_present.h"

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_ready;
static int g_reported;
static int g_fail_logged;

/* Create the GLES 2 context SDL owns; g_lock held. */
static int create_context(void) {
  if (!g_window) {
    if (!g_fail_logged++)
      rcr_log("[gl] no SDL window yet; cannot make a GL context\n");
    return 0;
  }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
  SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
  SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
  SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);

  g_gl_ctx = SDL_GL_CreateContext(g_window);
  if (!g_gl_ctx) {
    rcr_log("[gl] SDL_GL_CreateContext failed: %s\n", SDL_GetError());
    return 0;
  }
  if (SDL_GL_MakeCurrent(g_window, g_gl_ctx) != 0) {
    rcr_log("[gl] SDL_GL_MakeCurrent failed: %s\n", SDL_GetError());
    SDL_GL_DeleteContext(g_gl_ctx);
    g_gl_ctx = NULL;
    return 0;
  }
  return 1;
}

int rcr_egl_ensure(void) {
  int ok = 1;
  pthread_mutex_lock(&g_lock);
  if (!g_window) {
    if (!g_fail_logged++)
      rcr_log("[gl] no SDL window; cannot bring up GL\n");
    ok = 0;
  } else {
    if (!g_gl_ctx)
      ok = create_context();
    if (ok && SDL_GL_GetCurrentContext() != g_gl_ctx) {
      if (SDL_GL_MakeCurrent(g_window, g_gl_ctx) != 0) {
        rcr_log("[gl] SDL_GL_MakeCurrent failed: %s\n", SDL_GetError());
        ok = 0;
      }
    }
    if (ok) {
      g_ready = 1;
      if (!g_reported) {
        /* The engine paces itself; a vsync'ed swap would make its frame
         * timing unpredictable and can add a frame of input latency. */
        if (SDL_GL_SetSwapInterval(0) != 0)
          rcr_log("[gl] swap interval 0 not accepted: %s\n", SDL_GetError());
        g_reported = 1;
        rcr_log("[gl] SDL GLES 2 context: RGBA8, depth 24, stencil 8, "
                "swap interval 0\n");
      }
    }
  }
  pthread_mutex_unlock(&g_lock);
  return ok;
}

void rcr_egl_swap(void) {
  if (!g_window)
    return;
  /* main.c may have created the context itself; in that case ensure() is
   * still what marks it ready the first time a frame is swapped. */
  if (!g_ready && !rcr_egl_ensure())
    return;
  if (SDL_GL_GetCurrentContext() != g_gl_ctx && !rcr_egl_ensure())
    return;
  a30_present_frame();
  SDL_GL_SwapWindow(g_window);
}
