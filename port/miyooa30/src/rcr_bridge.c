/* rcr_bridge.c -- the hook layer between the engine's static SDL2 and the
 * host window/context/present, plus the Android_JNI_File* file hooks.
 *
 * The engine's libRCRDX.so carries a static SDL2 (org.libsdl.app.SDLActivity
 * generation, ~2.0.9) and calls it through exported public entry points.
 * Those entry points are patched with so_util's ARM hooker so that:
 *
 *   SDL_CreateWindow        -> the host's 480x640 panel window
 *   SDL_GL_CreateContext    -> the host's GLES2 context (rcr_gl.c)
 *   SDL_GL_SwapWindow/Buffers -> a30_present rotates 640x480 -> panel, then
 *                              the host swap
 *   SDL_GetWindowSize / SDL_GL_GetDrawableSize -> 640x480 (the game's
 *                              viewport space; the panel stays 480x640)
 *   the rest of the window-touching public API -> host forwards or no-ops
 *
 * The engine's own rendering imports (gl*) are bound by imports_a30.c
 * straight to the device driver, so they draw into whatever context is
 * current on the calling thread -- the host context, created on the main
 * thread, which is also the thread SDL_main runs on.
 *
 * Android_JNI_FileOpen/Read/Write/Seek/Size/Close are the engine's file
 * I/O (GameMaker FileIO/FilePackage). They are hooked to plain file I/O in
 * the game folder: "assets/<name>" maps to <gamedir>/assets/<name> (what
 * rcrsetup extracts from the APK) and every other path goes through the
 * bionic translation (/data/data/com.vblank.RCRDX/... and /sdcard/... land
 * under the game folder). The handle is an opaque pointer; the engine only
 * ever passes it back to the same six functions.
 *
 * Android_SetScreenResolution is deliberately NOT hooked: the engine feeds
 * it from its own metrics, and the hooked window-size API is what the game
 * actually renders against.
 */
#include <dlfcn.h>
#include <errno.h>
#include <time.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL2/SDL.h>
#include <GLES2/gl2.h>

#include "a30.h"
#include "so_util.h"

/* ------------------------------------------------------------------ state */

static int g_hooked;
static int g_present_ready;
static int g_window_destroyed;

/* ------------------------------------------------------------ file handles */

typedef struct {
  uint8_t pad[40]; /* keep the engine-observed offsets stable */
  FILE *file;      /* +40 */
  long pos;        /* +44 */
  long size;       /* +48 */
} rcr_file_handle;

/* "assets/<name>" -> <gamedir>/assets/<name>; everything else -> the bionic
 * path translation inside rcr_bionic_fopen. */
static FILE *file_fopen(const char *path, const char *mode) {
  char mapped[1024];
  if (path && !strncmp(path, "assets/", 7)) {
    snprintf(mapped, sizeof mapped, "%s/assets/%s", g_data_path, path + 7);
    FILE *f = fopen(mapped, mode);
    if (!f)
      rcr_log("[file] %s -> %s failed: %s", path, mapped, strerror(errno));
    return f;
  }
  return rcr_bionic_fopen(path, mode);
}

/* Android_JNI_FileOpen(void *rw, const char *path, const char *mode) -> int.
 *
 * SDL_RWFromFile tries native fopen() FIRST (our rcr_bionic_fopen, which does
 * the Android->host path translation); it calls this JNI entry point ONLY as a
 * fallback when that fopen() returned NULL, handing it the freshly
 * SDL_AllocRW()'d ops as arg0.  On a phone the fallback opens the file through
 * Java; on the A30 host every real file is already reachable via native fopen
 * (rcrsetup extracted the APK assets), so this fallback is only ever reached
 * for files that genuinely do not exist -- e.g. the first-run save slot
 * rtsave0.rsv.  It MUST return < 0 so SDL_RWFromFile yields NULL and the game
 * takes its "no save file" path.  Returning 0/NULL made SDL treat the open as
 * SUCCESS (it only tests `< 0`), then read/write the unpopulated RWops and
 * fcheckexists() closed the garbage ops pointer -> SIGSEGV in fclose. */
int rcr_file_open(void *rw, const char *path, const char *mode) {
  static int logged;
  (void)rw;
  if (logged++ < 8)
    rcr_log("[file] JNI-fallback open '%s' mode '%s' refused (native fopen "
            "already failed; host has no Java file bridge)",
            path ? path : "(null)", mode ? mode : "(null)");
  return -1;
}

size_t rcr_file_read(void *handle, void *buf, size_t size, size_t count) {
  rcr_file_handle *h = handle;
  if (!h || !h->file || !buf)
    return 0;
  size_t got = fread(buf, size, count, h->file);
  h->pos += (long)(got * size);
  return got;
}

size_t rcr_file_write(void *handle, const void *buf, size_t size, size_t count) {
  rcr_file_handle *h = handle;
  if (!h || !h->file || !buf)
    return 0;
  size_t put = fwrite(buf, size, count, h->file);
  h->pos += (long)(put * size);
  return put;
}

int rcr_file_seek(void *handle, long off, int whence) {
  rcr_file_handle *h = handle;
  if (!h || !h->file)
    return -1;
  /* bionic's fseek is (stream, off, whence); the engine's wrapper may swap
   * the last two. Sanity-check and accept either order. */
  if (whence < 0 || whence > 2) {
    int w = (int)off;
    long o = off;
    if (w >= 0 && w <= 2) {
      rcr_log("[file] seek argument order swapped (off=%ld whence=%d)", o, w);
      off = o;
      whence = w;
    }
  }
  if (fseek(h->file, off, whence) != 0)
    return -1;
  h->pos = ftell(h->file);
  return 0;
}

long rcr_file_size(void *handle) {
  rcr_file_handle *h = handle;
  return h ? h->size : -1;
}

int rcr_file_close(void *handle) {
  rcr_file_handle *h = handle;
  if (!h)
    return -1;
  {
    uintptr_t ra = (uintptr_t)__builtin_return_address(0);
    uintptr_t lb = g_mod.load_bias;
    int inlib = (ra >= lb && ra < lb + 0x320000);
    rcr_log("[file] close handle=%p h->file=%p caller=%s+0x%lx",
            handle, (void *)h->file, inlib ? "lib" : "other",
            (unsigned long)(inlib ? ra - lb : ra));
  }
  int r = h->file ? fclose(h->file) : -1;
  free(h);
  return r;
}

/* ------------------------------------------------- host window API (hooks) */

SDL_Window *rcr_host_create_window(const char *title, int x, int y, int w, int h,
                                   Uint32 flags) {
  (void)x;
  (void)y;
  (void)flags;
  rcr_log("[bridge] engine SDL_CreateWindow(\"%s\", %dx%d) -> host panel window",
          title ? title : "(null)", w, h);
  if (g_window)
    return g_window;

  int pw = RCR_PANEL_W, ph = RCR_PANEL_H;
  a30_present_panel_size(&pw, &ph);
  g_window = SDL_CreateWindow(title && *title ? title : "Retro City Rampage DX",
                              SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                              pw, ph,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN_DESKTOP);
  if (!g_window)
    g_window = SDL_CreateWindow("Retro City Rampage DX", SDL_WINDOWPOS_UNDEFINED,
                                SDL_WINDOWPOS_UNDEFINED, pw, ph, SDL_WINDOW_OPENGL);
  if (!g_window) {
    rcr_log("[bridge] SDL_CreateWindow FAILED: %s (driver=%s)", SDL_GetError(),
            SDL_GetCurrentVideoDriver() ? SDL_GetCurrentVideoDriver() : "?");
    return NULL;
  }
  g_window_destroyed = 0;
  return g_window;
}

void rcr_host_destroy_window(SDL_Window *w) {
  (void)w;
  /* The host window outlives the engine's request; main() tears it down. */
  g_window_destroyed = 1;
  rcr_log("[bridge] engine SDL_DestroyWindow noted (host window kept)");
}

void *rcr_host_gl_create_context(SDL_Window *w) {
  (void)w;
  rcr_log("[bridge] engine SDL_GL_CreateContext");
  if (!rcr_egl_ensure())
    return NULL;
  if (!g_present_ready) {
    g_present_ready = a30_present_init(g_window) ? 1 : 0;
    if (!g_present_ready)
      rcr_log("[bridge] present FBO init failed");
  }
  rcr_log("[bridge] engine SDL_GL_CreateContext -> host context %p",
          (void *)g_gl_ctx);
  return g_gl_ctx;
}

void rcr_host_gl_swap(void) {
  rcr_egl_swap(); /* ensure current, rotate-present, host swap */
}

int rcr_host_get_window_size(SDL_Window *w, int *ww, int *hh) {
  (void)w;
  if (ww)
    *ww = RCR_GAME_W;
  if (hh)
    *hh = RCR_GAME_H;
  rcr_log("[bridge] engine SDL_GetWindowSize -> %dx%d", RCR_GAME_W, RCR_GAME_H);
  return 0;
}

void *rcr_host_gl_get_proc_address(const char *name) {
  void *p = NULL;
  static void *gles;
  if (!gles)
    gles = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_GLOBAL);
  if (gles)
    p = dlsym(gles, name);
  if (!p)
    p = dlsym(RTLD_DEFAULT, name);
  return p;
}

/* ------------------------------------------------------- small hook bodies */

static void bridge_noop(void) {}
static int bridge_zero(void) { return 0; }

/* SDLTest_CommonInit checks SDL_SetWindowDisplayMode and bails to its error
 * path (SDL_main rc=2) if it fails; the host panel has no mode list, so
 * accept the requested mode as a no-op. Min/max sizes are advisory. */
static int bridge_set_display_mode(SDL_Window *w, SDL_DisplayMode *mode) {
  (void)w;
  rcr_log("[bridge] engine SDL_SetWindowDisplayMode(%dx%d@%d) -> ok",
          mode ? mode->w : 0, mode ? mode->h : 0, mode ? mode->refresh_rate : 0);
  return 0;
}
static int bridge_one(void) { return 1; }
static int bridge_neg1(void) { return -1; }

/* SDL_GL_LoadLibrary: the engine's GM runtime calls it and treats a negative
 * result as "no GL" and exits before SDL_GL_CreateContext (first device boot,
 * 2026-12-20). The host context already exists, so report success. */
static int bridge_gl_load_library(const char *path) {
  rcr_log("[bridge] engine SDL_GL_LoadLibrary(%s) -> host context",
          path ? path : "default");
  return 0;
}

static void bridge_set_attr(int attr, int value) {
  rcr_log("[bridge] SDL_GL_SetAttribute(%d, %d)", attr, value);
  SDL_GL_SetAttribute(attr, value);
}
static int bridge_get_attr(int attr, int *value) {
  int r = SDL_GL_GetAttribute(attr, value);
  rcr_log("[bridge] SDL_GL_GetAttribute(%d) -> %d (%d)", attr, r,
          value ? *value : -1);
  return r;
}
static void bridge_set_swap_interval(int interval) {
  SDL_GL_SetSwapInterval(interval ? 0 : interval); /* never vsync-lock the host */
}
static int bridge_get_swap_interval(int *interval) {
  if (interval)
    *interval = 0;
  return 0;
}
static int bridge_drawable_size(SDL_Window *w, int *ww, int *hh) {
  return rcr_host_get_window_size(w, ww, hh);
}

/* ------------------------------------------------- display queries
 * The engine carries its own static SDL2 whose video state is uninitialised
 * here: SDL_CreateWindow is hooked to the host window, so the engine's own
 * window/display object never got a size.  SDLTest_CommonInit sizes the
 * game's canvas from SDL_GetDisplayBounds(0) -> ... -> SDL_GetDisplayDPI(0)
 * (SDLGetDisplayBounds@0xc25e4, disassembled): the Android backend answers
 * bounds {0,0,-1,-1} with no window, and the game turns that into
 * width=abs(r-l)+1=2, height=2, which then makes SDL_Render::RefreshSize
 * place its 512x320 texture at dst=(-143,-119,288,240) -- just a clipped
 * corner on the panel.  Report the 640x480 virtual display the rest of the
 * host hooks already present (SDL_GetWindowSize), with the engine's own
 * reference DPI (326; it divides the DPI it sees by 326 to pick its UI/logo
 * resource tier, and a factor of exactly 1.0 is the middle tier). */
static void bridge_fill_display_mode(SDL_DisplayMode *mode) {
  if (!mode)
    return;
  mode->format = SDL_PIXELFORMAT_RGB888;
  mode->w = RCR_GAME_W;
  mode->h = RCR_GAME_H;
  mode->refresh_rate = 60;
  mode->driverdata = NULL;
}
static int bridge_get_num_video_displays(void) { return 1; }
static int bridge_get_display_bounds(int display, SDL_Rect *rect) {
  if (display != 0)
    return -1;
  if (rect) {
    rect->x = 0;
    rect->y = 0;
    rect->w = RCR_GAME_W;
    rect->h = RCR_GAME_H;
  }
  return 0;
}
static int bridge_get_display_dpi(int display, float *ddpi, float *hdpi,
                                  float *vdpi) {
  if (display != 0)
    return -1;
  if (ddpi)
    *ddpi = 326.0f;
  if (hdpi)
    *hdpi = 326.0f;
  if (vdpi)
    *vdpi = 326.0f;
  return 0;
}
static int bridge_get_display_mode(int display, int mode_index,
                                   SDL_DisplayMode *mode) {
  if (display != 0 || mode_index != 0)
    return -1;
  bridge_fill_display_mode(mode);
  return 0;
}
static int bridge_get_current_display_mode(int display, SDL_DisplayMode *mode) {
  return bridge_get_display_mode(display, 0, mode);
}
static int bridge_get_desktop_display_mode(int display, SDL_DisplayMode *mode) {
  return bridge_get_display_mode(display, 0, mode);
}
static int bridge_get_num_display_modes(int display) {
  return display == 0 ? 1 : -1;
}
static int bridge_get_window_display_index(SDL_Window *w) {
  (void)w;
  return 0;
}
static void bridge_set_title(SDL_Window *w, const char *title) {
  (void)w;
  (void)title;
}
/* Keep the engine's SDL_Delay pacing the audio thread.  SDL_RunAudio calls
 * it once per 2048-sample buffer (~42 ms at 48000 Hz); log the first values
 * so a missing call / zero delay is visible in the device log. */
static void bridge_sdl_delay(Uint32 ms) {
  static int logged;
  if (logged++ < 6)
    rcr_log("[bridge] engine SDL_Delay(%u ms)", (unsigned)ms);
  if (ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
  }
}

static void bridge_ext_supported(const char *name) {
  (void)name;
}
static void bridge_make_current(SDL_Window *w, SDL_GLContext c) {
  (void)w;
  rcr_log("[bridge] engine SDL_GL_MakeCurrent(%p)", (void *)c);
  if (c)
    SDL_GL_MakeCurrent(g_window, g_gl_ctx);
}

/* ------------------------------------------------------------- hook install */

static int hook(so_module *mod, const char *name, uintptr_t target) {
  uintptr_t addr = so_symbol(mod, name);
  if (!addr) {
    rcr_log("[bridge] hook target %s not found (build mismatch?)", name);
    return 0;
  }
  hook_addr(addr, target);
  rcr_log("[bridge] hooked %s @ 0x%x", name, (unsigned)addr);
  return 1;
}

int rcr_bridge_install(so_module *mod) {
  if (g_hooked || !mod)
    return g_hooked;

  int n = 0;
  /* window + GL */
  n += hook(mod, "SDL_CreateWindow", (uintptr_t)rcr_host_create_window);
  n += hook(mod, "SDL_DestroyWindow", (uintptr_t)rcr_host_destroy_window);
  n += hook(mod, "SDL_GL_CreateContext", (uintptr_t)rcr_host_gl_create_context);
  n += hook(mod, "SDL_GL_DeleteContext", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_GL_SwapWindow", (uintptr_t)rcr_host_gl_swap);
  n += hook(mod, "SDL_GL_SwapBuffers", (uintptr_t)rcr_host_gl_swap);
  n += hook(mod, "SDL_GL_MakeCurrent", (uintptr_t)bridge_make_current);
  n += hook(mod, "SDL_GL_SetAttribute", (uintptr_t)bridge_set_attr);
  n += hook(mod, "SDL_GL_GetAttribute", (uintptr_t)bridge_get_attr);
  n += hook(mod, "SDL_GL_SetSwapInterval", (uintptr_t)bridge_set_swap_interval);
  n += hook(mod, "SDL_GL_GetSwapInterval", (uintptr_t)bridge_get_swap_interval);
  n += hook(mod, "SDL_GL_GetProcAddress", (uintptr_t)rcr_host_gl_get_proc_address);
  n += hook(mod, "SDL_GL_ExtensionSupported", (uintptr_t)bridge_ext_supported);
  n += hook(mod, "SDL_GL_LoadLibrary", (uintptr_t)bridge_gl_load_library);
  n += hook(mod, "SDL_GetWindowSize", (uintptr_t)rcr_host_get_window_size);
  n += hook(mod, "SDL_GL_GetDrawableSize", (uintptr_t)bridge_drawable_size);
  n += hook(mod, "SDL_SetWindowTitle", (uintptr_t)bridge_set_title);
  n += hook(mod, "SDL_ShowWindow", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_HideWindow", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_RaiseWindow", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_MaximizeWindow", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_MinimizeWindow", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_SetWindowBordered", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_SetWindowPosition", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_SetWindowMinimumSize", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_SetWindowMaximumSize", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_SetWindowDisplayMode", (uintptr_t)bridge_set_display_mode);
  n += hook(mod, "SDL_SetWindowFullscreen", (uintptr_t)bridge_zero);
  n += hook(mod, "SDL_GetWindowFlags", (uintptr_t)bridge_one);
  n += hook(mod, "SDL_ShowCursor", (uintptr_t)bridge_zero);
  n += hook(mod, "SDL_SetWindowGrab", (uintptr_t)bridge_noop);
  n += hook(mod, "SDL_Delay", (uintptr_t)bridge_sdl_delay);
  n += hook(mod, "SDL_Delay_REAL", (uintptr_t)bridge_sdl_delay);

  /* engine-static SDL display queries: report the host's virtual 640x480
   * display instead of the uninitialised Android backend's 2x2 bounds (see
   * bridge_get_display_bounds). */
  n += hook(mod, "SDL_GetNumVideoDisplays", (uintptr_t)bridge_get_num_video_displays);
  n += hook(mod, "SDL_GetDisplayBounds", (uintptr_t)bridge_get_display_bounds);
  n += hook(mod, "SDL_GetDisplayDPI", (uintptr_t)bridge_get_display_dpi);
  n += hook(mod, "SDL_GetDisplayMode", (uintptr_t)bridge_get_display_mode);
  n += hook(mod, "SDL_GetCurrentDisplayMode", (uintptr_t)bridge_get_current_display_mode);
  n += hook(mod, "SDL_GetDesktopDisplayMode", (uintptr_t)bridge_get_desktop_display_mode);
  n += hook(mod, "SDL_GetNumDisplayModes", (uintptr_t)bridge_get_num_display_modes);
  n += hook(mod, "SDL_GetWindowDisplayIndex", (uintptr_t)bridge_get_window_display_index);

  /* engine 2D renderer -> host SDL2 renderer (rcr_render.c) */
  n += rcr_render_install(mod);

  /* engine file I/O */
  n += hook(mod, "Android_JNI_FileOpen", (uintptr_t)rcr_file_open);
  n += hook(mod, "Android_JNI_FileRead", (uintptr_t)rcr_file_read);
  n += hook(mod, "Android_JNI_FileWrite", (uintptr_t)rcr_file_write);
  n += hook(mod, "Android_JNI_FileSeek", (uintptr_t)rcr_file_seek);
  n += hook(mod, "Android_JNI_FileSize", (uintptr_t)rcr_file_size);
  n += hook(mod, "Android_JNI_FileClose", (uintptr_t)rcr_file_close);

  rcr_log("[bridge] %d hooks installed", n);
  g_hooked = n > 0;
  return g_hooked;
}