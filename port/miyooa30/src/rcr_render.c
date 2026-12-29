/* rcr_render.c -- the engine's SDL2 2D renderer API on the host SDL2 renderer.
 *
 * The game's main() is SDL2's test harness: SDLTest_CommonInit() creates the
 * window and an SDL_Renderer (accelerated, no OpenGL flag), and the game's
 * whole picture is drawn through SDL_Render* (SDL_RenderCopyEx, Lock/Unlock
 * of a 512x320 RGB565 streaming buffer, RenderClear, RenderPresent, ...).
 * The engine's own static SDL renderer is the Android EGL/GLES2 backend and
 * cannot come up here (no Android native window), so every public SDL_Render
 * entry point the game reaches is patched to the host SDL2 renderer
 * (opengles2 on the device's Mali SDL video driver).
 *
 * The A30 panel is physically 480x640 (portrait) and the game draws in a
 * 640x480 landscape space. The host renderer therefore draws into an
 * offscreen 640x480 target texture; SDL_RenderPresent() then draws that
 * texture rotated onto the 480x640 window and swaps (the same rotation the
 * raw-GL a30_present path applies, controlled by A30_ROTATE / A30_FLIP_X /
 * A30_FLIP_Y).
 */
#include <SDL2/SDL.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a30.h"
#include "so_util.h"

#define RCR_OUT_W 640
#define RCR_OUT_H 480

static SDL_Renderer *g_r;
static SDL_Texture *g_target;
static double g_angle;
static SDL_RendererFlip g_flip = SDL_FLIP_NONE;
static int g_presented;
static int g_calllog;
static int g_callseq;
static int g_dump;
static unsigned g_n_present, g_n_copy, g_n_copyex, g_n_fill, g_n_clear;

static void call_log(const char *fmt, ...) {
  if (!g_calllog || g_callseq >= 80)
    return;
  g_callseq++;
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  rcr_log("[rcall] %s", buf);
}

static void dump_raw(const char *tag, unsigned idx, const void *data,
                     size_t bytes) {
  if (!g_dump)
    return;
  char path[96];
  snprintf(path, sizeof path, "/tmp/rcr_%s_%03u.raw", tag, idx);
  FILE *f = fopen(path, "wb");
  if (f) {
    fwrite(data, 1, bytes, f);
    fclose(f);
    rcr_log("[dump] wrote %s (%lu bytes)", path, (unsigned long)bytes);
  }
}
static int g_fail_logged;

/* A30_ROTATE matches a30_present: 90 means the game picture (640x480) is
 * rotated 90 degrees counter-clockwise onto the portrait panel, which is
 * SDL_RenderCopyEx's clockwise angle 270. */
static void read_rotation(void) {
  const char *v = getenv("A30_ROTATE");
  int rot = v && *v ? atoi(v) : 90;
  rot %= 360;
  if (rot < 0)
    rot += 360;
  switch (rot) {
  case 0: g_angle = 0.0; break;
  case 90: g_angle = 270.0; break;
  case 180: g_angle = 180.0; break;
  case 270: g_angle = 90.0; break;
  default: g_angle = 270.0; break;
  }
  int fx = getenv("A30_FLIP_X") && atoi(getenv("A30_FLIP_X"));
  int fy = getenv("A30_FLIP_Y") && atoi(getenv("A30_FLIP_Y"));
  g_flip = (fx ? SDL_FLIP_HORIZONTAL : 0) | (fy ? SDL_FLIP_VERTICAL : 0);
}

static SDL_Renderer *renderer_or_warn(void) {
  if (!g_r && !g_fail_logged++)
    rcr_log("[render] SDL_Render call before a renderer exists");
  return g_r;
}

/* ------------------------------------------------------------ lifecycle */

static SDL_Renderer *host_create_renderer(Uint32 flags) {
  if (g_r)
    return g_r;
  if (!g_window) {
    rcr_log("[render] no host window; cannot create renderer");
    return NULL;
  }
  read_rotation();
  /* Prefer the accelerated (opengles2) backend; the engine retries with
   * flags 0 itself if we fail, which would land on software. */
  SDL_Renderer *r = NULL;
  if (flags & SDL_RENDERER_ACCELERATED) {
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengles2");
    r = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!r) {
      rcr_log("[render] host opengles2 renderer failed: %s", SDL_GetError());
      r = SDL_CreateRenderer(g_window, -1, flags);
    }
  } else {
    r = SDL_CreateRenderer(g_window, -1, flags);
  }
  if (!r) {
    rcr_log("[render] SDL_CreateRenderer failed: %s", SDL_GetError());
    return NULL;
  }
  SDL_RendererInfo info;
  if (SDL_GetRendererInfo(r, &info) == 0)
    rcr_log("[render] SDL_CreateRenderer(flags=0x%x) -> '%s' flags=0x%x",
            flags, info.name ? info.name : "?", info.flags);
  else
    rcr_log("[render] SDL_CreateRenderer(flags=0x%x) -> %p", flags, (void *)r);

  /* Draw the game into a 640x480 texture so present() can rotate it onto
   * the portrait panel. The engine's logical coordinate space is 640x480
   * (SDL_GetWindowSize / SDL_GL_GetDrawableSize hooks). */
  if (info.flags & SDL_RENDERER_TARGETTEXTURE) {
    g_target = SDL_CreateTexture(r, SDL_PIXELFORMAT_ARGB8888,
                                 SDL_TEXTUREACCESS_TARGET, RCR_OUT_W, RCR_OUT_H);
    if (g_target) {
      SDL_SetTextureBlendMode(g_target, SDL_BLENDMODE_NONE);
      SDL_SetRenderTarget(r, g_target);
      SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
      SDL_RenderClear(r);
    } else {
      rcr_log("[render] target texture failed: %s", SDL_GetError());
    }
  } else {
    rcr_log("[render] host renderer has no target-texture support");
  }
  g_r = r;
  return r;
}

static SDL_Renderer *hook_create_renderer(SDL_Window *w, int index, Uint32 flags) {
  (void)w;
  (void)index;
  return host_create_renderer(flags);
}

static void hook_destroy_renderer(SDL_Renderer *r) {
  rcr_log("[render] engine SDL_DestroyRenderer(%p)", (void *)r);
  if (g_target) {
    SDL_DestroyTexture(g_target);
    g_target = NULL;
  }
  if (g_r && r == g_r) {
    SDL_DestroyRenderer(g_r);
    g_r = NULL;
  }
}

static int hook_get_renderer_info(SDL_Renderer *r, SDL_RendererInfo *info) {
  (void)r;
  if (!renderer_or_warn() || !info)
    return -1;
  return SDL_GetRendererInfo(g_r, info);
}

static int hook_get_renderer_output_size(SDL_Renderer *r, int *w, int *h) {
  (void)r;
  /* The renderer's live target is the 640x480 texture; the engine's game
   * space is 640x480. */
  if (w)
    *w = RCR_OUT_W;
  if (h)
    *h = RCR_OUT_H;
  return 0;
}

static SDL_Renderer *hook_get_renderer(SDL_Renderer *r) {
  return r ? r : g_r;
}

/* ------------------------------------------------------------ textures */

static SDL_Texture *hook_create_texture(SDL_Renderer *r, Uint32 format,
                                        int access, int w, int h) {
  (void)r;
  if (!renderer_or_warn())
    return NULL;
  return SDL_CreateTexture(g_r, format, access, w, h);
}

static SDL_Texture *hook_create_texture_from_surface(SDL_Renderer *r,
                                                     SDL_Surface *s) {
  (void)r;
  if (!renderer_or_warn())
    return NULL;
  return SDL_CreateTextureFromSurface(g_r, s);
}

static void hook_destroy_texture(SDL_Texture *t) {
  if (t)
    SDL_DestroyTexture(t);
}

static int hook_update_texture(SDL_Texture *t, const SDL_Rect *rect,
                               const void *pixels, int pitch) {
  return SDL_UpdateTexture(t, rect, pixels, pitch);
}

static int hook_lock_texture(SDL_Texture *t, const SDL_Rect *rect,
                             void **pixels, int *pitch) {
  return SDL_LockTexture(t, rect, pixels, pitch);
}

static void hook_unlock_texture(SDL_Texture *t) {
  if (t)
    SDL_UnlockTexture(t);
}

static int hook_set_texture_blend_mode(SDL_Texture *t, SDL_BlendMode m) {
  return SDL_SetTextureBlendMode(t, m);
}
static int hook_set_texture_alpha_mod(SDL_Texture *t, Uint8 a) {
  return SDL_SetTextureAlphaMod(t, a);
}
static int hook_set_texture_color_mod(SDL_Texture *t, Uint8 r, Uint8 g, Uint8 b) {
  return SDL_SetTextureColorMod(t, r, g, b);
}

/* -------------------------------------------------------- render calls */

static int hook_set_render_draw_color(SDL_Renderer *r, Uint8 cr, Uint8 cg,
                                      Uint8 cb, Uint8 ca) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_SetRenderDrawColor(g_r, cr, cg, cb, ca);
}

static int hook_get_render_draw_color(SDL_Renderer *r, Uint8 *cr, Uint8 *cg,
                                      Uint8 *cb, Uint8 *ca) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_GetRenderDrawColor(g_r, cr, cg, cb, ca);
}

static int hook_set_render_draw_blend_mode(SDL_Renderer *r, SDL_BlendMode m) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_SetRenderDrawBlendMode(g_r, m);
}

static int hook_render_clear(SDL_Renderer *r) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  g_n_clear++;
  call_log("RenderClear");
  return SDL_RenderClear(g_r);
}

static int hook_render_copy(SDL_Renderer *r, SDL_Texture *t,
                            const SDL_Rect *src, const SDL_Rect *dst) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  g_n_copy++;
  int tw = 0, th = 0;
  SDL_QueryTexture(t, NULL, NULL, &tw, &th);
  call_log("RenderCopy tex=%dx%d src=(%d,%d,%d,%d) dst=(%d,%d,%d,%d)",
           tw, th, src ? src->x : -1, src ? src->y : -1, src ? src->w : -1,
           src ? src->h : -1, dst ? dst->x : -1, dst ? dst->y : -1,
           dst ? dst->w : -1, dst ? dst->h : -1);
  return SDL_RenderCopy(g_r, t, src, dst);
}

/* SOFTFP: the engine (armeabi-v7a soft-float) passes `double angle` in core
 * registers/stack; without pcs("aapcs") the compiler reads VFP d0 (garbage)
 * and misreads center/flip, applying a bogus transform to every sprite. */
SOFTFP static int hook_render_copy_ex(SDL_Renderer *r, SDL_Texture *t,
                               const SDL_Rect *src, const SDL_Rect *dst,
                               double angle, const SDL_Point *center,
                               SDL_RendererFlip flip) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  g_n_copyex++;
  int tw = 0, th = 0;
  SDL_QueryTexture(t, NULL, NULL, &tw, &th);
  call_log("RenderCopyEx tex=%dx%d src=(%d,%d,%d,%d) dst=(%d,%d,%d,%d) a=%.0f",
           tw, th, src ? src->x : -1, src ? src->y : -1, src ? src->w : -1,
           src ? src->h : -1, dst ? dst->x : -1, dst ? dst->y : -1,
           dst ? dst->w : -1, dst ? dst->h : -1, angle);
  return SDL_RenderCopyEx(g_r, t, src, dst, angle, center, flip);
}

static int hook_render_fill_rects(SDL_Renderer *r, const SDL_Rect *rects,
                                  int count) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  g_n_fill += (unsigned)count;
  if (count > 0)
    call_log("RenderFillRects n=%d first=(%d,%d,%d,%d)", count, rects->x,
             rects->y, rects->w, rects->h);
  return SDL_RenderFillRects(g_r, rects, count);
}

static int hook_render_draw_rect(SDL_Renderer *r, const SDL_Rect *rect) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawRect(g_r, rect);
}

static int hook_render_draw_rects(SDL_Renderer *r, const SDL_Rect *rects,
                                  int count) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawRects(g_r, rects, count);
}

static int hook_render_draw_lines(SDL_Renderer *r, const SDL_Point *pts,
                                  int count) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawLines(g_r, pts, count);
}

static int hook_render_draw_points(SDL_Renderer *r, const SDL_Point *pts,
                                   int count) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawPoints(g_r, pts, count);
}

static int hook_render_draw_point(SDL_Renderer *r, int x, int y) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawPoint(g_r, x, y);
}

static int hook_render_draw_line(SDL_Renderer *r, int x1, int y1, int x2,
                                 int y2) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderDrawLine(g_r, x1, y1, x2, y2);
}

static int hook_render_read_pixels(SDL_Renderer *r, const SDL_Rect *rect,
                                   Uint32 format, void *pixels, int pitch) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderReadPixels(g_r, rect, format, pixels, pitch);
}

static int hook_render_flush(SDL_Renderer *r) {
  (void)r;
  return g_r ? SDL_RenderFlush(g_r) : 0;
}

/* --------------------------------------------------------------- state */

static int hook_set_viewport(SDL_Renderer *r, const SDL_Rect *rect) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  call_log("SetViewport(%d,%d,%d,%d)", rect ? rect->x : -1,
           rect ? rect->y : -1, rect ? rect->w : -1, rect ? rect->h : -1);
  return SDL_RenderSetViewport(g_r, rect);
}
static void hook_get_viewport(SDL_Renderer *r, SDL_Rect *rect) {
  (void)r;
  if (renderer_or_warn())
    SDL_RenderGetViewport(g_r, rect);
}
SOFTFP static int hook_set_scale(SDL_Renderer *r, float sx, float sy) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  call_log("SetScale(%.3f,%.3f)", sx, sy);
  return SDL_RenderSetScale(g_r, sx, sy);
}
static void hook_get_scale(SDL_Renderer *r, float *sx, float *sy) {
  (void)r;
  if (renderer_or_warn())
    SDL_RenderGetScale(g_r, sx, sy);
}
static int hook_set_logical_size(SDL_Renderer *r, int w, int h) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  call_log("SetLogicalSize(%d,%d)", w, h);
  return SDL_RenderSetLogicalSize(g_r, w, h);
}
static void hook_get_logical_size(SDL_Renderer *r, int *w, int *h) {
  (void)r;
  if (renderer_or_warn())
    SDL_RenderGetLogicalSize(g_r, w, h);
}
static int hook_set_clip_rect(SDL_Renderer *r, const SDL_Rect *rect) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  call_log("SetClipRect(%d,%d,%d,%d)", rect ? rect->x : -1,
           rect ? rect->y : -1, rect ? rect->w : -1, rect ? rect->h : -1);
  return SDL_RenderSetClipRect(g_r, rect);
}
static void hook_get_clip_rect(SDL_Renderer *r, SDL_Rect *rect) {
  (void)r;
  if (renderer_or_warn())
    SDL_RenderGetClipRect(g_r, rect);
}
static SDL_bool hook_is_clip_enabled(SDL_Renderer *r) {
  (void)r;
  if (!renderer_or_warn())
    return SDL_FALSE;
  return SDL_RenderIsClipEnabled(g_r);
}
static int hook_set_integer_scale(SDL_Renderer *r, SDL_bool enable) {
  (void)r;
  if (!renderer_or_warn())
    return -1;
  return SDL_RenderSetIntegerScale(g_r, enable);
}
static SDL_bool hook_get_integer_scale(SDL_Renderer *r) {
  (void)r;
  if (!renderer_or_warn())
    return SDL_FALSE;
  return SDL_RenderGetIntegerScale(g_r);
}
static SDL_bool hook_target_supported(SDL_Renderer *r) {
  (void)r;
  return g_target ? SDL_TRUE : SDL_FALSE;
}

/* ------------------------------------------------------------- present */

static int hook_render_present(SDL_Renderer *r) {
  (void)r;
  if (!renderer_or_warn())
    return -1;

  if (!g_target) {
    /* No offscreen target: draw straight to the window. */
    SDL_RenderPresent(g_r);
    return 0;
  }

  /* Diagnostics: dump the 640x480 game target before the rotated present. */
  unsigned pidx = g_n_present;
  if (g_dump && (pidx < 3 || pidx % 30 == 0)) {
    static Uint32 *tbuf;
    if (!tbuf)
      tbuf = malloc((size_t)RCR_OUT_W * RCR_OUT_H * 4);
    if (tbuf &&
        SDL_RenderReadPixels(g_r, NULL, SDL_PIXELFORMAT_ARGB8888, tbuf,
                             RCR_OUT_W * 4) == 0)
      dump_raw("tgt", pidx, tbuf, (size_t)RCR_OUT_W * RCR_OUT_H * 4);
    else
      rcr_log("[dump] target ReadPixels failed: %s", SDL_GetError());
  }

  /* Save the engine's renderer state so the rotated present does not
   * disturb the next frame's logical size / scale / viewport / clip. */
  int lw = 0, lh = 0;
  SDL_RenderGetLogicalSize(g_r, &lw, &lh);
  float sx = 1.0f, sy = 1.0f;
  SDL_RenderGetScale(g_r, &sx, &sy);
  SDL_Rect vp = {0, 0, RCR_OUT_W, RCR_OUT_H};
  SDL_RenderGetViewport(g_r, &vp);
  SDL_Rect clip = {0, 0, 0, 0};
  SDL_RenderGetClipRect(g_r, &clip);
  SDL_bool clip_on = SDL_RenderIsClipEnabled(g_r);
  SDL_bool intscale = SDL_RenderGetIntegerScale(g_r);
  Uint8 cr = 0, cg = 0, cb = 0, ca = 255;
  SDL_GetRenderDrawColor(g_r, &cr, &cg, &cb, &ca);
  SDL_BlendMode dbm = SDL_BLENDMODE_NONE;
  SDL_GetRenderDrawBlendMode(g_r, &dbm);

  SDL_RenderSetClipRect(g_r, NULL);
  SDL_RenderSetLogicalSize(g_r, 0, 0);
  SDL_RenderSetScale(g_r, 1.0f, 1.0f);
  SDL_RenderSetIntegerScale(g_r, SDL_FALSE);
  SDL_RenderSetViewport(g_r, NULL);
  SDL_SetRenderTarget(g_r, NULL);

  SDL_SetRenderDrawBlendMode(g_r, SDL_BLENDMODE_NONE);
  SDL_SetRenderDrawColor(g_r, 0, 0, 0, 255);
  SDL_RenderClear(g_r);

  int ow = 0, oh = 0;
  SDL_GetRendererOutputSize(g_r, &ow, &oh);
  /* SDL_RenderCopyEx maps the texture onto dstrect FIRST and then rotates
   * that quad around its center.  For a 90/270-degree turn the pre-rotation
   * rect must therefore be the swapped-size rectangle centred on the panel:
   * 640x480 for a 480x640 panel, at (-80, 80).  Passing the panel rect itself
   * squashed the picture to 480x640 and then rotated it, clipping away most
   * of it (the sheared corner patch seen on the panel). */
  SDL_Rect dst;
  if (g_angle == 90.0 || g_angle == 270.0) {
    dst.w = oh;
    dst.h = ow;
    dst.x = (ow - dst.w) / 2;
    dst.y = (oh - dst.h) / 2;
  } else {
    dst.x = 0;
    dst.y = 0;
    dst.w = ow;
    dst.h = oh;
  }
  SDL_Texture *target = g_target;
  SDL_SetTextureBlendMode(target, SDL_BLENDMODE_NONE);
  SDL_RenderCopyEx(g_r, target, NULL, &dst, g_angle, NULL, g_flip);
  if (g_dump && (pidx < 3 || pidx % 30 == 0)) {
    static Uint32 *wbuf;
    size_t need = (size_t)ow * (size_t)oh * 4;
    if (!wbuf)
      wbuf = malloc(need);
    if (wbuf && SDL_RenderReadPixels(g_r, NULL, SDL_PIXELFORMAT_ARGB8888, wbuf,
                                     ow * 4) == 0)
      dump_raw("win", pidx, wbuf, need);
    else
      rcr_log("[dump] window ReadPixels failed: %s", SDL_GetError());
  }
  SDL_RenderPresent(g_r);
  if (!g_presented++)
    rcr_log("[render] first present: %dx%d game -> %dx%d panel, angle %.0f flip 0x%x",
            RCR_OUT_W, RCR_OUT_H, ow, oh, g_angle, (unsigned)g_flip);
  if (!pidx || (pidx % 300) == 0)
    rcr_log("[render] present #%u: copies=%u copyex=%u fillrects=%u clears=%u "
            "(dst %d,%d %dx%d)", pidx + 1, g_n_copy, g_n_copyex, g_n_fill,
            g_n_clear, dst.x, dst.y, dst.w, dst.h);
  g_n_present++;

  /* Back to the offscreen target, and restore the engine's state. */
  SDL_SetRenderTarget(g_r, target);
  SDL_SetRenderDrawBlendMode(g_r, dbm);
  SDL_SetRenderDrawColor(g_r, cr, cg, cb, ca);
  SDL_RenderSetLogicalSize(g_r, lw, lh);
  SDL_RenderSetScale(g_r, sx, sy);
  SDL_RenderSetIntegerScale(g_r, intscale);
  SDL_RenderSetViewport(g_r, &vp);
  if (clip_on)
    SDL_RenderSetClipRect(g_r, &clip);
  return 0;
}

/* ---------------------------------------------------------------- hints */

static SDL_bool hook_set_hint(const char *name, const char *value) {
  if (name && !strcmp(name, "SDL_RENDER_SCALE_QUALITY"))
    rcr_log("[render] SDL_SetHint(%s, %s)", name, value ? value : "");
  return SDL_SetHint(name, value);
}

/* ------------------------------------------------------------ install */

static int hook(so_module *mod, const char *name, uintptr_t target) {
  uintptr_t addr = so_symbol(mod, name);
  if (!addr)
    return 0;
  hook_addr(addr, target);
  return 1;
}

int rcr_render_install(so_module *mod) {
  int n = 0;
  g_calllog = getenv("RCR_CALL_LOG") != NULL;
  g_dump = getenv("RCR_DUMP_FRAME") != NULL;
  n += hook(mod, "SDL_CreateRenderer", (uintptr_t)hook_create_renderer);
  n += hook(mod, "SDL_DestroyRenderer", (uintptr_t)hook_destroy_renderer);
  n += hook(mod, "SDL_GetRenderer", (uintptr_t)hook_get_renderer);
  n += hook(mod, "SDL_GetRendererInfo", (uintptr_t)hook_get_renderer_info);
  n += hook(mod, "SDL_GetRendererOutputSize", (uintptr_t)hook_get_renderer_output_size);

  n += hook(mod, "SDL_CreateTexture", (uintptr_t)hook_create_texture);
  n += hook(mod, "SDL_CreateTextureFromSurface", (uintptr_t)hook_create_texture_from_surface);
  n += hook(mod, "SDL_DestroyTexture", (uintptr_t)hook_destroy_texture);
  n += hook(mod, "SDL_UpdateTexture", (uintptr_t)hook_update_texture);
  n += hook(mod, "SDL_LockTexture", (uintptr_t)hook_lock_texture);
  n += hook(mod, "SDL_UnlockTexture", (uintptr_t)hook_unlock_texture);
  n += hook(mod, "SDL_SetTextureBlendMode", (uintptr_t)hook_set_texture_blend_mode);
  n += hook(mod, "SDL_SetTextureAlphaMod", (uintptr_t)hook_set_texture_alpha_mod);
  n += hook(mod, "SDL_SetTextureColorMod", (uintptr_t)hook_set_texture_color_mod);

  n += hook(mod, "SDL_SetRenderDrawColor", (uintptr_t)hook_set_render_draw_color);
  n += hook(mod, "SDL_GetRenderDrawColor", (uintptr_t)hook_get_render_draw_color);
  n += hook(mod, "SDL_SetRenderDrawBlendMode", (uintptr_t)hook_set_render_draw_blend_mode);
  n += hook(mod, "SDL_RenderClear", (uintptr_t)hook_render_clear);
  n += hook(mod, "SDL_RenderCopy", (uintptr_t)hook_render_copy);
  n += hook(mod, "SDL_RenderCopyEx", (uintptr_t)hook_render_copy_ex);
  n += hook(mod, "SDL_RenderFillRects", (uintptr_t)hook_render_fill_rects);
  n += hook(mod, "SDL_RenderDrawRect", (uintptr_t)hook_render_draw_rect);
  n += hook(mod, "SDL_RenderDrawRects", (uintptr_t)hook_render_draw_rects);
  n += hook(mod, "SDL_RenderDrawLines", (uintptr_t)hook_render_draw_lines);
  n += hook(mod, "SDL_RenderDrawPoints", (uintptr_t)hook_render_draw_points);
  n += hook(mod, "SDL_RenderDrawPoint", (uintptr_t)hook_render_draw_point);
  n += hook(mod, "SDL_RenderDrawLine", (uintptr_t)hook_render_draw_line);
  n += hook(mod, "SDL_RenderReadPixels", (uintptr_t)hook_render_read_pixels);
  n += hook(mod, "SDL_RenderFlush", (uintptr_t)hook_render_flush);

  n += hook(mod, "SDL_RenderSetViewport", (uintptr_t)hook_set_viewport);
  n += hook(mod, "SDL_RenderGetViewport", (uintptr_t)hook_get_viewport);
  n += hook(mod, "SDL_RenderSetScale", (uintptr_t)hook_set_scale);
  n += hook(mod, "SDL_RenderGetScale", (uintptr_t)hook_get_scale);
  n += hook(mod, "SDL_RenderSetLogicalSize", (uintptr_t)hook_set_logical_size);
  n += hook(mod, "SDL_RenderGetLogicalSize", (uintptr_t)hook_get_logical_size);
  n += hook(mod, "SDL_RenderSetClipRect", (uintptr_t)hook_set_clip_rect);
  n += hook(mod, "SDL_RenderGetClipRect", (uintptr_t)hook_get_clip_rect);
  n += hook(mod, "SDL_RenderIsClipEnabled", (uintptr_t)hook_is_clip_enabled);
  n += hook(mod, "SDL_RenderSetIntegerScale", (uintptr_t)hook_set_integer_scale);
  n += hook(mod, "SDL_RenderGetIntegerScale", (uintptr_t)hook_get_integer_scale);
  n += hook(mod, "SDL_RenderTargetSupported", (uintptr_t)hook_target_supported);

  n += hook(mod, "SDL_RenderPresent", (uintptr_t)hook_render_present);
  n += hook(mod, "SDL_SetHint", (uintptr_t)hook_set_hint);

  rcr_log("[render] %d renderer hooks installed", n);
  return n;
}
