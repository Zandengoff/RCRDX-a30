/* main.c -- Retro City Rampage DX on the Miyoo A30.
 *
 * Loads the user's Android libRCRDX.so (armeabi-v7a, soft-float, static
 * SDL2 + GameMaker-derived runtime) into this hard-float Linux process,
 * supplies the bionic/JNI/GL boundary, hooks the engine's static SDL onto
 * the host window/context/present (rcr_bridge.c), then runs the app's real
 * lifecycle: JNI_OnLoad -> nativeInit -> SDL_main (which blocks until the
 * game exits). A platform thread injects A30 pad input through the
 * engine's Android_On* event functions and drains audio to ALSA.
 */
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <SDL2/SDL.h>

#include "a30.h"

so_module g_mod;
char g_data_path[512] = ".";
volatile int g_running;
volatile int g_exit_requested;
SDL_Window *g_window;
SDL_GLContext g_gl_ctx;
RcrNative g_nat;
void *g_activity_cls;
JObj *g_activity_obj;

/* Mapped ranges captured from /proc/self/maps during a fatal dump, so the
 * page-tail reader below never touches an unmapped page (which would kill the
 * handler before the rest of the diagnostics are flushed). */
#define RCR_MAP_MAX 160
static uintptr_t g_map_start[RCR_MAP_MAX];
static uintptr_t g_map_end[RCR_MAP_MAX];
static int g_map_count;

static int addr_is_mapped(uintptr_t a) {
  for (int i = 0; i < g_map_count; i++)
    if (a >= g_map_start[i] && a < g_map_end[i])
      return 1;
  return 0;
}

static void fatal_signal(int sig, siginfo_t *si, void *ctx) {
  ucontext_t *uc = (ucontext_t *)ctx;
  uintptr_t lb = g_mod.load_bias;
  uintptr_t pc = 0, lr = 0, sp = 0;
  if (uc) {
    pc = uc->uc_mcontext.arm_pc;
    lr = uc->uc_mcontext.arm_lr;
    sp = uc->uc_mcontext.arm_sp;
  }
  rcr_log("[fatal] signal %d at %p in pid %d tid %d", sig,
          si ? si->si_addr : NULL, (int)getpid(), (int)syscall(SYS_gettid));
  rcr_log("[fatal] pc=%p (lib+0x%lx) lr=%p (lib+0x%lx) sp=%p",
          (void *)pc, (unsigned long)(pc - lb), (void *)lr,
          (unsigned long)(lr - lb), (void *)sp);
  if (uc)
    rcr_log("[fatal] r0=%08lx r1=%08lx r2=%08lx r3=%08lx r4=%08lx r5=%08lx "
            "r6=%08lx r7=%08lx r8=%08lx r9=%08lx r10=%08lx fp=%08lx",
            (unsigned long)uc->uc_mcontext.arm_r0,
            (unsigned long)uc->uc_mcontext.arm_r1,
            (unsigned long)uc->uc_mcontext.arm_r2,
            (unsigned long)uc->uc_mcontext.arm_r3,
            (unsigned long)uc->uc_mcontext.arm_r4,
            (unsigned long)uc->uc_mcontext.arm_r5,
            (unsigned long)uc->uc_mcontext.arm_r6,
            (unsigned long)uc->uc_mcontext.arm_r7,
            (unsigned long)uc->uc_mcontext.arm_r8,
            (unsigned long)uc->uc_mcontext.arm_r9,
            (unsigned long)uc->uc_mcontext.arm_r10,
            (unsigned long)uc->uc_mcontext.arm_fp);
  {
    Dl_info di;
    if (dladdr((void *)pc, &di))
      rcr_log("[fatal] pc module=%s base=%p off=0x%lx sym=%s",
              di.dli_fname ? di.dli_fname : "?", di.dli_fbase,
              (unsigned long)(pc - (uintptr_t)di.dli_fbase),
              di.dli_sname ? di.dli_sname : "?");
    if (dladdr((void *)lr, &di))
      rcr_log("[fatal] lr module=%s base=%p off=0x%lx sym=%s",
              di.dli_fname ? di.dli_fname : "?", di.dli_fbase,
              (unsigned long)(lr - (uintptr_t)di.dli_fbase),
              di.dli_sname ? di.dli_sname : "?");
  }
  /* maps first: always safe (read(2)) and the ground truth for the heap
   * layout; also harvest the ranges for the guarded page-tail reader. */
  g_map_count = 0;
  {
    int fd = open("/proc/self/maps", O_RDONLY);
    if (fd >= 0) {
      static char mbuf[16384];
      static char line[512];
      int l = 0;
      ssize_t r;
      rcr_log("[fatal] ---- maps ----");
      while ((r = read(fd, mbuf, sizeof mbuf)) > 0) {
        for (ssize_t i = 0; i < r; i++) {
          if (mbuf[i] == '\n' || l >= (int)sizeof line - 1) {
            line[l] = 0;
            rcr_log("[fatal] map: %s", line);
            if (g_map_count < RCR_MAP_MAX) {
              unsigned long s = 0, e = 0;
              if (sscanf(line, "%lx-%lx", &s, &e) == 2) {
                g_map_start[g_map_count] = (uintptr_t)s;
                g_map_end[g_map_count] = (uintptr_t)e;
                g_map_count++;
              }
            }
            l = 0;
          } else {
            line[l++] = mbuf[i];
          }
        }
      }
      if (l) {
        line[l] = 0;
        rcr_log("[fatal] map: %s", line);
      }
      close(fd);
    }
  }
  {
    Dl_info di;
    /* a few words of stack for a hand backtrace */
    if (sp) {
      uintptr_t *st = (uintptr_t *)sp;
      for (int i = 0; i < 256; i += 8)
        rcr_log("[fatal] stk+%d: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx",
                i * 4, (unsigned long)st[i], (unsigned long)st[i + 1],
                (unsigned long)st[i + 2], (unsigned long)st[i + 3],
                (unsigned long)st[i + 4], (unsigned long)st[i + 5],
                (unsigned long)st[i + 6], (unsigned long)st[i + 7]);
    }
    /* stack scan: words that look like code addresses inside the game
     * library, the host binary or any dlopen'ed module */
    if (sp) {
      Dl_info hd;
      uintptr_t host_base = 0;
      if (dladdr((void *)fatal_signal, &hd))
        host_base = (uintptr_t)hd.dli_fbase;
      uintptr_t *st = (uintptr_t *)sp;
      int shown = 0;
      for (int i = 0; i < 1024 && shown < 60; i++) {
        uintptr_t v = st[i];
        if (v < 0x10000)
          continue;
        Dl_info d3;
        int is_lib = (v >= lb + 0x70000 && v < lb + 0x2e0000);
        if (is_lib) {
          rcr_log("[fatal] scan+0x%x: %p lib+0x%lx", i * 4, (void *)v,
                  (unsigned long)(v - lb));
          shown++;
        } else if (host_base && v >= host_base && v < host_base + 0x60000) {
          rcr_log("[fatal] scan+0x%x: %p host+0x%lx", i * 4, (void *)v,
                  (unsigned long)(v - host_base));
          shown++;
        } else if (dladdr((void *)v, &d3) && d3.dli_fbase &&
                   strcmp(d3.dli_fname ? d3.dli_fname : "", "/lib/libc.so.6")) {
          rcr_log("[fatal] scan+0x%x: %p %s+0x%lx", i * 4, (void *)v,
                  d3.dli_fname ? d3.dli_fname : "?",
                  (unsigned long)(v - (uintptr_t)d3.dli_fbase));
          shown++;
        }
      }
    }
    /* frame-pointer walk: [fp] = caller fp, [fp+4] = return address */
    uintptr_t fpv = uc ? uc->uc_mcontext.arm_fp : 0;
    for (int i = 0; i < 24 && fpv && (fpv & 3) == 0 &&
                    fpv >= sp && fpv < sp + 0x20000; i++) {
      uintptr_t *f = (uintptr_t *)fpv;
      uintptr_t ret = f[1];
      Dl_info d2;
      if (dladdr((void *)ret, &d2))
        rcr_log("[fatal] bt%d: %p %s+0x%lx %s", i, (void *)ret,
                d2.dli_fname ? d2.dli_fname : "?",
                (unsigned long)(ret - (uintptr_t)d2.dli_fbase),
                d2.dli_sname ? d2.dli_sname : "?");
      else
        rcr_log("[fatal] bt%d: %p (not in a module)", i, (void *)ret);
      if (f[0] <= fpv || f[0] > sp + 0x20000)
        break;
      fpv = f[0];
    }
    (void)di;
  }
  rcr_memtrace_dump();
  /* Page-tail reader: only dump the 256 bytes below the fault page when the
   * maps table says that page is actually mapped. */
  if (si && si->si_addr) {
    uintptr_t pg = (uintptr_t)si->si_addr & ~(uintptr_t)0xfff;
    uintptr_t below = pg - 0x1000; /* page containing the 256-byte tail */
    if (addr_is_mapped(below) && addr_is_mapped(pg - 4)) {
      uintptr_t *w = (uintptr_t *)(pg - 0x100);
      rcr_log("[fatal] page tail (fault page %p, below=%p mapped):",
              (void *)pg, (void *)below);
      for (int i = 0; i < 64; i += 8)
        rcr_log("[fatal]  -0x%03x: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx",
                (int)(0x100 - i * 4), (unsigned long)w[i],
                (unsigned long)w[i + 1], (unsigned long)w[i + 2],
                (unsigned long)w[i + 3], (unsigned long)w[i + 4],
                (unsigned long)w[i + 5], (unsigned long)w[i + 6],
                (unsigned long)w[i + 7]);
    } else {
      rcr_log("[fatal] page tail skipped: fault page %p / below %p not mapped",
              (void *)pg, (void *)below);
    }
  }
  rcr_log_flush();
  _exit(128 + sig);
}

static void install_signals(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = fatal_signal;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSEGV, &sa, NULL);
  sigaction(SIGABRT, &sa, NULL);
  sigaction(SIGILL, &sa, NULL);
  sigaction(SIGBUS, &sa, NULL);
  sigaction(SIGFPE, &sa, NULL);
}

static void set_data_path(void) {
  const char *env = getenv("RCR_DIR");
  if (!env || !*env)
    env = getenv("RCR_A30_DIR");
  if (!env || !*env)
    env = ".";
  char resolved[PATH_MAX];
  const char *use = realpath(env, resolved) ? resolved : env;
  size_t n = strlen(use);
  if (n >= sizeof g_data_path)
    n = sizeof g_data_path - 1;
  memcpy(g_data_path, use, n);
  g_data_path[n] = 0;
  rcr_log("[boot] game folder: %s", g_data_path);
}

/* Resolve the engine's exported lifecycle + injector entry points. */
static void find_natives(void) {
#define NAT(field, sym, required)                                                \
  do {                                                                           \
    g_nat.field = (void *)so_try_find_addr_rx(&g_mod, sym);                      \
    rcr_log("[boot] %-42s %s", sym, g_nat.field ? "found" : "MISSING");          \
    if ((required) && !g_nat.field)                                              \
      rcr_fatal("the game library has no " sym);                                 \
  } while (0)
  NAT(native_init, "Java_org_libsdl_app_SDLActivity_nativeInit", 1);
  NAT(native_quit, "Java_org_libsdl_app_SDLActivity_nativeQuit", 0);
  NAT(native_pause, "Java_org_libsdl_app_SDLActivity_nativePause", 0);
  NAT(native_resume, "Java_org_libsdl_app_SDLActivity_nativeResume", 0);
  NAT(on_pad_down, "Android_OnPadDown", 0);
  NAT(on_pad_up, "Android_OnPadUp", 0);
  NAT(on_joy, "Android_OnJoy", 0);
  NAT(on_hat, "Android_OnHat", 0);
  NAT(on_key_down, "Android_OnKeyDown", 0);
  NAT(on_key_up, "Android_OnKeyUp", 0);
  NAT(add_joystick, "Android_AddJoystick", 0);
  NAT(jni_on_load, "JNI_OnLoad", 1);
#undef NAT
}

/* Remove Android-only entries from the engine's option menus.  The game
 * ships Android item defs in each UIMenuDef's item array, selected by the
 * item's click callback symbol.  Blanking a def makes its text id 0: the
 * UIMenu navigation/draw paths skip text-id-0 entries just like separators,
 * so the row disappears from the list with no dead cursor stop. */
static void remove_menu_item(const char *menu_sym, const char *click_sym,
                             const char *label) {
  uintptr_t def = so_symbol(&g_mod, menu_sym);
  uintptr_t click = so_symbol(&g_mod, click_sym);
  if (!def || !click) {
    rcr_log("[patch] %s: symbols missing (menu=%p click=%p)", label,
            (void *)def, (void *)click);
    return;
  }
  uint16_t count = *(const uint16_t *)(def + 0x30);
  uint8_t *items = *(uint8_t *const *)(def + 0x3c);
  for (unsigned i = 0; i < count; i++) {
    uint8_t *it = items + (size_t)i * 0x40;
    if (*(uintptr_t *)(it + 0x24) == click) {
      memset(it, 0, 0x40);
      rcr_log("[patch] removed %s from %s (item %u/%u)", label, menu_sym, i,
              (unsigned)count);
      return;
    }
  }
  rcr_log("[patch] %s item not found in %s", label, menu_sym);
}

static void patch_menu_options(void) {
  remove_menu_item("UIMD_HelpAndOptions",
      "_Z52UIMenuItemProc_GooglePlayGamesServicesSignin_onClickP6UIMenuPK9UIMenuDef",
      "Google Play sign-in");
  remove_menu_item("UIMD_Controls",
      "_Z33UIMenuItemProc_ButtonSize_onClickP6UIMenuPK9UIMenuDef",
      "Button Size");
  remove_menu_item("UIMD_Controls",
      "_Z36UIMenuItemProc_ButtonSpacing_onClickP6UIMenuPK9UIMenuDef",
      "Button Spacing");
  remove_menu_item("UIMD_Controls",
      "_Z37UIMenuItemProc_ButtonPosition_onClickP6UIMenuPK9UIMenuDef",
      "Button Position");
}

/* The Android build draws virtual touch-screen controls on top of the game
 * (SDL_Draw -> TouchButtons_Render -> TouchButton::Render).  This port uses
 * the real controller path, so suppress that overlay entirely: even with
 * Plat_Input_IsGamepadConnected() set, the game can flash/highlight touch
 * buttons for tutorials/feedback.  Replace TouchButtons_Render with `bx lr`
 * so no touch button can ever be drawn. */
static void disable_touch_controls(void) {
  uintptr_t render = so_symbol(&g_mod, "_Z19TouchButtons_RenderP12SDL_Renderer");
  if (!render) {
    rcr_log("[patch] TouchButtons_Render missing; touch overlay left as-is");
    return;
  }
  uint32_t *insn = (uint32_t *)(render & ~(uintptr_t)1);
  *insn = 0xE12FFF1Eu; /* ARM: bx lr */
  rcr_log("[patch] disabled touch-screen control rendering");
}

static void arm_b(uint32_t *insn, uintptr_t at, uintptr_t target,
                  uint32_t cond) {
  intptr_t delta = (intptr_t)target - (intptr_t)(at + 8);
  *insn = cond | ((uint32_t)(delta >> 2) & 0x00FFFFFFu);
}

/* Music-loop fixes:
 * 1) The title theme is requested once with loop=0 in
 *    MG_TitleScreen::Title_Setup (track 1, type 1, callback NULL).  The
 *    engine's MusicCache stops at EOF and the title screen goes silent after
 *    one play-through; patch that call's loop argument to 1 so it loops.
 * 2) Radio songs are one-shots (loop=0) that normally chain via the
 *    GameAudio callback, but while a GameFreeze is active (e.g. the
 *    first-time "SELECT YOUR DRIVING CONTROLS" prompt) music stops instead
 *    of continuing.  Promote radio tracks (eMusicType 3) to looping while a
 *    freeze is active, and on GameFreeze::Unfreeze clear that loop flag and
 *    expire the track timer so the normal next-track callback resumes. */
static void patch_music_loops(void) {
  uintptr_t game = so_symbol(&g_mod, "game");
  uintptr_t gameaudio = so_symbol(&g_mod, "gameaudio");
  uintptr_t nesaudio = so_symbol(&g_mod, "nesaudio");
  uintptr_t playmusic =
      so_symbol(&g_mod, "_ZN9GameAudio9PlayMusicEht10eMusicTypePFvjE");
  uintptr_t unfreeze = so_symbol(&g_mod, "_ZN10GameFreeze8UnfreezeEv");
  uintptr_t render = so_symbol(&g_mod, "_Z19TouchButtons_RenderP12SDL_Renderer");
  uintptr_t cave_b =
      so_symbol(&g_mod, "_ZN14MG_TitleScreen18s_cbTitleMusicDoneEj");
  if (!game || !gameaudio || !nesaudio || !playmusic || !unfreeze ||
      !render || !cave_b) {
    rcr_log("[patch] music loop patch: missing symbols (game=%p ga=%p na=%p "
            "pm=%p uf=%p render=%p cave=%p)",
            (void *)game, (void *)gameaudio, (void *)nesaudio,
            (void *)playmusic, (void *)unfreeze, (void *)render,
            (void *)cave_b);
    return;
  }

  /* (1) Title theme: mov r1,#1; mov r2,#0; mov r3,#1; str r5,[sp] */
  uintptr_t title = so_symbol(&g_mod, "_ZN14MG_TitleScreen11Title_SetupEv");
  int title_patched = 0;
  if (title) {
    uint32_t *w = (uint32_t *)title;
    for (unsigned i = 0; i + 3 < 220 / 4; i++) {
      if (w[i] == 0xE3A01001u && w[i + 1] == 0xE3A02000u &&
          w[i + 2] == 0xE3A03001u && w[i + 3] == 0xE58D5000u) {
        w[i + 1] = 0xE3A02001u; /* mov r2,#1: loop the title track */
        title_patched = 1;
        break;
      }
    }
  }
  rcr_log("[patch] title theme loop: %s",
          title_patched ? "patched" : "NOT FOUND");

  /* (2a) Hook GameAudio::PlayMusic entry: while frozen, radio loop=0 -> 1.
   * Stub lives at TouchButtons_Render+8 (its first instruction is bx lr). */
  uintptr_t ca = (render & ~(uintptr_t)1) + 8;
  {
    uint32_t *s = (uint32_t *)ca;
    s[0] = 0xE3530003u;                 /* cmp r3, #3 (eMusicType radio) */
    arm_b(&s[1], ca + 4, ca + 36, 0x1A000000u); /* bne orig */
    s[2] = 0xE3520000u;                 /* cmp r2, #0 (loop flag) */
    arm_b(&s[3], ca + 12, ca + 36, 0x1A000000u); /* bne orig */
    s[4] = 0xE59FC000u | 0x14u;         /* ldr ip,[pc,#0x14] -> &game */
    s[5] = 0xE59CC044u;                 /* ldr ip,[ip,#0x44] freeze mode */
    s[6] = 0xE35C0000u;                 /* cmp ip, #0 */
    arm_b(&s[7], ca + 28, ca + 36, 0x0A000000u); /* beq orig */
    s[8] = 0xE3A02001u;                 /* mov r2, #1 (loop) */
    s[9] = 0xE92D4DF0u;                 /* push {r4-r8,sl,fp,lr} orig */
    arm_b(&s[10], ca + 40, playmusic + 4, 0xEA000000u);
    s[11] = (uint32_t)game;
    arm_b((uint32_t *)(playmusic & ~(uintptr_t)1), playmusic & ~(uintptr_t)1,
          ca, 0xEA000000u);             /* b stub */
  }

  /* (2b) Hook GameFreeze::Unfreeze entry: if a radio track was loop-promoted,
   * clear the loop flag and expire the countdown so the normal callback fires. */
  {
    uint32_t *s = (uint32_t *)cave_b;
    s[0] = 0xE59F1030u;                 /* ldr r1,[pc,#0x30] -> &gameaudio */
    s[1] = 0xE1D110BCu;                 /* ldrh r1,[r1,#12] active type */
    s[2] = 0xE3510003u;                 /* cmp r1, #3 */
    arm_b(&s[3], cave_b + 12, cave_b + 48, 0x1A000000u); /* bne orig */
    s[4] = 0xE59F1024u;                 /* ldr r1,[pc,#0x24] -> &nesaudio */
    s[5] = 0xE5D12033u;                 /* ldrb r2,[r1,#0x33] loop flag */
    s[6] = 0xE3520000u;                 /* cmp r2, #0 */
    arm_b(&s[7], cave_b + 28, cave_b + 48, 0x0A000000u); /* beq orig */
    s[8] = 0xE3A02000u;                 /* mov r2, #0 */
    s[9] = 0xE5C12033u;                 /* strb r2,[r1,#0x33] */
    s[10] = 0xE1C122B4u;                /* strh r2,[r1,#0x24] */
    s[11] = 0xE5812038u;                /* str r2,[r1,#0x38] timer=0 */
    s[12] = 0xE92D4C70u;                /* push {r4,r5,r6,sl,fp,lr} orig */
    arm_b(&s[13], cave_b + 52, unfreeze + 4, 0xEA000000u);
    s[14] = (uint32_t)gameaudio;
    s[15] = (uint32_t)nesaudio;
    arm_b((uint32_t *)(unfreeze & ~(uintptr_t)1), unfreeze & ~(uintptr_t)1,
          cave_b, 0xEA000000u);         /* b stub */
  }
  rcr_log("[patch] radio loop while frozen: patched");
}

static int load_game(void) {
  char path[768];
  const char *lib = getenv("RCR_LIBRARY");
  if (!lib || !*lib)
    lib = RCR_LIBRARY;
  snprintf(path, sizeof path, "%s/%s", g_data_path, lib);

  rcr_log("[boot] loading %s", path);
  if (so_load(&g_mod, path) < 0)
    return -1;
  so_relocate(&g_mod);
  int left = so_resolve(&g_mod, (so_default_dynlib *)a30_imports,
                        a30_imports_count * (int)sizeof(so_default_dynlib), 0);
  rcr_log("[boot] imported symbols left unresolved: %d", left);
  {
    /* The engine's ARM unwinder picks its exidx strategy by reading the GOT
     * slot it uses for __gnu_Unwind_Find_exidx: nonzero -> call it (path A),
     * zero -> fall back to built-in bounds (path B). Log both slots so a
     * mis-binding is visible. */
    uintptr_t fe = (uintptr_t)rcr_unwind_find_exidx;
    uintptr_t *glob = (uintptr_t *)(g_mod.load_bias + 0x2F1C1C);
    uintptr_t *jump = (uintptr_t *)(g_mod.load_bias + 0x2F6644);
    rcr_log("[boot] unwind GOT: Find_exidx=%p glob@2F1C1C=%p jump@2F6644=%p",
            (void *)fe, (void *)*glob, (void *)*jump);
  }
  if (left) {
    rcr_log("[boot] WARNING: unresolved imports; check imports_a30.c and the "
            "library version (scripts/check-imports.sh)");
    return -1;
  }
  if (!rcr_bridge_install(&g_mod))
    rcr_log("[boot] WARNING: bridge hooks not fully installed");
  so_flush_caches(&g_mod);
  find_natives();
  patch_menu_options();
  disable_touch_controls();
  patch_music_loops();
  so_flush_caches(&g_mod); /* code patches above */
  so_finalize(&g_mod);
  return 0;
}

/* The app's Java side, answered by jni_core: one SDLActivity instance is
 * the receiver every native gets. */
static void run_jni(int with_on_load) {
  jni_init();
  rcr_java_patch_monitors();
  /* On a phone the receiver is the app's Activity (a SDLActivity subclass);
   * matching that keeps instance-class lookups on the class that declares
   * the GM platform helpers. */
  g_activity_obj = jni_new(RCR_CLS_APP_ACTIVITY);
  g_activity_cls = jni_class(RCR_CLS_APP_ACTIVITY)->obj;
  rcr_log("[boot] %s class=%p object=%p", RCR_CLS_ACTIVITY, g_activity_cls,
          (void *)g_activity_obj);
  if (with_on_load && g_nat.jni_on_load) {
    jint ver = g_nat.jni_on_load(g_jni_vm, NULL);
    rcr_log("[boot] JNI_OnLoad -> 0x%x", (unsigned)ver);
  }
}

static void host_sdl_init(void) {
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0)
    rcr_fatal("SDL_Init: %s", SDL_GetError());
  if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0)
    rcr_log("[audio] SDL audio init failed: %s", SDL_GetError());
  /* The device SDL2 needs SDL_VIDEODRIVER=mali + the Mali GL/EGL paths, and
   * it has consumed them by now. The engine's static SDL2 also reads these
   * and has no "mali" driver of its own (its only video driver is the
   * Android one), so SDL_Init(VIDEO) inside SDL_main would fail on the
   * value. Drop them for the engine's sake; the host window/context are
   * already configured. */
  static const char *hide[] = {"SDL_VIDEODRIVER", "SDL_VIDEO_GL_DRIVER",
                               "SDL_VIDEO_EGL_DRIVER", "SDL_AUDIODRIVER", NULL};
  for (int i = 0; hide[i]; i++)
    if (getenv(hide[i])) {
      rcr_log("[boot] hiding %s from the engine's static SDL", hide[i]);
      unsetenv(hide[i]);
    }
}

static void host_sdl_quit(void) {
  rcr_audio_stop();
  rcr_input_shutdown();
  a30_present_shutdown();
  if (g_gl_ctx)
    SDL_GL_DeleteContext(g_gl_ctx);
  if (g_window)
    SDL_DestroyWindow(g_window);
  SDL_Quit();
}

/* The real boot: everything above, then nativeInit -- which builds argv,
 * calls SDL_main and blocks until the game exits. */
static int run_game(void) {
  /* Diagnostics: glibc's fatal heap messages default to /dev/tty; keep them
   * in the log (fd 2) so the fatal handler's dump is preceded by the text. */
  setenv("LIBC_FATAL_STDERR_", "1", 1);
  host_sdl_init();
  if (load_game() < 0) {
    host_sdl_quit();
    return -1;
  }
  run_jni(1);

  if (!rcr_audio_start())
    rcr_log("[boot] continuing without audio");
  rcr_input_init();
  if (!rcr_input_start_thread())
    rcr_log("[boot] input platform thread failed to start");

  g_running = 1;
  rcr_log("[boot] calling nativeInit (SDL_main will block here)");
  /* An empty String[] of launch arguments: argc becomes 1 (argv[0] is the
   * app name the library strdup()s itself). */
  JObj *args = jni_array('L', 0);
  int rc = g_nat.native_init(g_jni_env, g_activity_obj, args);
  rcr_log("[boot] nativeInit returned %d", rc);

  g_running = 0;
  g_exit_requested = 1;
  rcr_input_join_thread();
  host_sdl_quit();
  return rc;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;
  set_data_path();
  if (getenv("RCR_MEMLOG")) g_memlog = 1;
  rcr_config_load(g_data_path);
  rcr_bionic_init();
  install_signals();

  int load_only = getenv("RCR_LOAD_ONLY") != NULL;
  if (load_only) {
    rcr_log("[boot] LOAD_ONLY mode");
    if (load_game() < 0)
      rcr_fatal("load failed");
    if (!getenv("RCR_LOAD_ONLY_NOINIT")) {
      rcr_log("[boot] running constructors");
      so_execute_init_array(&g_mod);
    }
    if (getenv("RCR_LOAD_ONLY_JNI"))
      run_jni(1);
    rcr_log("[boot] LOAD_ONLY OK");
    rcr_log_flush();
    _exit(0);
  }

  rcr_icon_ensure(g_data_path);
  if (run_game() < 0) {
    rcr_log("[boot] game failed to start; see the log");
    rcr_log_flush();
    _exit(1);
  }
  rcr_log("[boot] clean exit");
  rcr_log_flush();
  _exit(0);
}