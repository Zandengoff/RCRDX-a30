#ifndef A30_PRESENT_H
#define A30_PRESENT_H

#include <SDL2/SDL.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Miyoo A30 presentation layer.
 *
 * The game renders a 640x480 landscape picture.  The A30 panel is a
 * 480x640 portrait panel mounted rotated, so the final picture has to be
 * rotated on the way to the window.  We keep the game on an offscreen FBO
 * and draw one rotated full-screen quad in swapBuffers().
 */

/* Physical window size for the current rotation (90/270 -> 480x640). */
void a30_present_panel_size(int *w, int *h);

/* Create the offscreen FBO and the present shader.  Call after the GL
 * context exists and is current. */
int a30_present_init(SDL_Window *window);

/* Hook target for glBindFramebuffer().  FBO 0 is redirected to the
 * offscreen target; all other FBOs pass through. */
void a30_present_bind_framebuffer(unsigned int target, unsigned int fbo);

/* Draw the rotated picture into the default framebuffer.  Call immediately
 * before SDL_GL_SwapWindow(). */
void a30_present_frame(void);

void a30_present_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
