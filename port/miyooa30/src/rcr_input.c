/* rcr_input.c -- A30 pad input, injected into the engine's static SDL2.
 *
 * The engine runs SDL_main on the main thread and blocks there; this module
 * runs on a platform thread started by main(). It reads the A30 pad through
 * the HOST SDL2 (game controller -> raw joystick -> keyboard fallback, the
 * same three tiers the JSR port validated on this hardware) and pushes
 * events into the ENGINE's static SDL through its exported injectors:
 *
 *   Android_OnPadDown(int device_id, int key_code)  / OnPadUp
 *   Android_OnJoy(int device_id, int axis, float value)
 *   Android_OnHat(int device_id, int hat, int value, int extra)
 *   Android_OnKeyDown(int key_code) / OnKeyUp
 *
 * key codes are Android KeyEvent numbers; the engine's own table (verified
 * by disassembly at 0x244b40: a jump table over key codes 4..203) maps them
 * to SDL controller buttons.
 *
 * Physical layout on the A30 (as in the JSR port):
 *   physical A (right)  = confirm/jump/accelerate   -> KEYCODE_BUTTON_A 96
 *   physical B (bottom) = cancel/back/brake         -> KEYCODE_BUTTON_B 97
 *   physical X (top)    = attack/shoot              -> KEYCODE_BUTTON_X 99
 *   physical Y (left)   = enter vehicle/radio       -> KEYCODE_BUTTON_Y 100
 *   L1/R1 (rear)        = shoulders                -> 102/103
 *   Start = pause -> KEYCODE_MENU 82, Select = map -> KEYCODE_BACK 4
 *   d-pad -> OnHat(0, 0, x, y) with x/y in -1..1, stick -> OnJoy axes 0/1
 *   L2/R2 (rear) -> OnJoy axes 4/5 (SDL triggers: rest -1.0, full +1.0)
 *   Home/Esc/Guide -> nativeQuit (posts SDL_QUIT; SDL_main returns)
 *
 * The engine's SDL maps the GameController trigger axes straight to raw
 * joystick axes 4/5 and converts them as (raw / 2) + 16384.  Uninjected
 * axes stay 0, which becomes 16384 and trips Plat_Input_Update's >16380
 * trigger threshold on every frame: eBtnMapId 5 (forward/A) and 6
 * (brake-reverse/B) are then permanently held, so the in-car "select your
 * driving controls" prompt can never see a fresh A press for Manual and
 * manual driving brakes instead of accelerating.  Always drive axes 4/5
 * to -1.0 (raw -32767 -> trigger 1) unless the A30 rear trigger is held.
 *
 * The host SDL exposes the A30 pad with Xbox *positions* (SDL A = bottom
 * printed B, SDL B = right printed A, SDL X = left printed Y, SDL Y = top
 * printed X), so read_gamecontroller translates positions to the printed
 * labels above.
 *
 * The keyboard fallback scancodes follow the JSR port's device-validated
 * set; several A30 firmware builds expose the built-in pad as key events
 * instead of a joystick. A30_PAD_PROBE=1 logs raw button/axis numbers to
 * settle the mapping on a given firmware build.
 */
#include <fcntl.h>
#include <linux/input.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "a30.h"
#include "util.h"

#define RCR_INPUT_HZ 125 /* platform-thread poll rate */
#define STICK_DEADZONE 0.12f

static SDL_GameController *g_gc;
static SDL_Joystick *g_joy;
static int g_connected;
static int g_inited;
static int g_keyboard_force;
static int g_joystick_registered;
static pthread_t g_thread;
static int g_thread_started;

/* The A30 Home/Menu button is gpio-keys KEY_ESC on event3; it also reaches
 * us through the virtual pad as GUIDE (BTN_MODE, raw button 8) and through
 * SDL's keyboard state.  Watch the Linux input devices directly as well so
 * Home always exits even if an SDL mapping/path misses it. */
#define RCR_EVDEV_MAX 32
static int g_evfd[RCR_EVDEV_MAX];
static int g_evfd_opened;
static unsigned long long g_exit_ms; /* monotonic ms when exit requested */

static unsigned long long mono_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (unsigned long long)ts.tv_sec * 1000ULL +
         (unsigned long long)ts.tv_nsec / 1000000ULL;
}

static void open_home_watch(void) {
  if (g_evfd_opened)
    return;
  g_evfd_opened = 1;
  for (int i = 0; i < RCR_EVDEV_MAX; i++)
    g_evfd[i] = -1;
  for (int i = 0; i < RCR_EVDEV_MAX; i++) {
    char path[40];
    snprintf(path, sizeof path, "/dev/input/event%d", i);
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd >= 0)
      g_evfd[i] = fd;
  }
}

static int poll_home_button(void) {
  int home = 0;
  for (int i = 0; i < RCR_EVDEV_MAX; i++) {
    int fd = g_evfd[i];
    if (fd < 0)
      continue;
    struct input_event evs[32];
    ssize_t n;
    while ((n = read(fd, evs, sizeof evs)) > 0) {
      size_t cnt = (size_t)n / sizeof evs[0];
      for (size_t j = 0; j < cnt; j++) {
        if (evs[j].type == EV_KEY && evs[j].value == 1 &&
            (evs[j].code == KEY_ESC || evs[j].code == KEY_HOME))
          home = 1;
      }
      if ((size_t)n < sizeof evs)
        break;
    }
  }
  return home;
}

static void close_home_watch(void) {
  for (int i = 0; i < RCR_EVDEV_MAX; i++) {
    if (g_evfd[i] >= 0)
      close(g_evfd[i]);
    g_evfd[i] = -1;
  }
  g_evfd_opened = 0;
}

typedef struct {
  int left, right, up, down;
  int confirm, cancel, attack, special;
  int l1, l2, r1, r2;
  int start, select, exit_now;
  float lx, ly;
} PadBits;

static float axis_unit(Sint16 value) {
  float v = (float)value / 32767.0f;
  if (v > 1.0f) v = 1.0f;
  if (v < -1.0f) v = -1.0f;
  return v;
}

static int gc_button(SDL_GameControllerButton b) {
  return g_gc && SDL_GameControllerGetButton(g_gc, b) ? 1 : 0;
}

/* A30 rear triggers arrive as SDL2 trigger axes (the GameController enum
 * has no trigger buttons); JSR's threshold, kept. */
static int gc_axis_pressed(SDL_GameControllerAxis a) {
  if (!g_gc)
    return 0;
  int v = (int)SDL_GameControllerGetAxis(g_gc, a);
  return (v > 16384 || v < -16384) ? 1 : 0;
}

static void read_gamecontroller(PadBits *p) {
  /* SDL reports the A30 virtual pad with Xbox *positions*: SDL A is the
   * bottom button (printed B), SDL B the right button (printed A), SDL X
   * the left button (printed Y), SDL Y the top button (printed X). Map the
   * printed labels to the engine's Android A/B/X/Y buttons. */
  p->confirm = gc_button(SDL_CONTROLLER_BUTTON_B);   /* printed A, right */
  p->cancel = gc_button(SDL_CONTROLLER_BUTTON_A);    /* printed B, bottom */
  p->attack = gc_button(SDL_CONTROLLER_BUTTON_Y);    /* printed X, top */
  p->special = gc_button(SDL_CONTROLLER_BUTTON_X);   /* printed Y, left */
  p->l1 = gc_button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER);
  p->r1 = gc_button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER);
  p->l2 = gc_axis_pressed(SDL_CONTROLLER_AXIS_TRIGGERLEFT);
  p->r2 = gc_axis_pressed(SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
  p->start = gc_button(SDL_CONTROLLER_BUTTON_START);
  p->select = gc_button(SDL_CONTROLLER_BUTTON_BACK);
  p->exit_now = gc_button(SDL_CONTROLLER_BUTTON_GUIDE);
  if (g_joy && SDL_JoystickNumButtons(g_joy) > 8 &&
      SDL_JoystickGetButton(g_joy, 8))
    p->exit_now = 1; /* BTN_MODE (Home) raw, independent of mapping */
  p->left = gc_button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
  p->right = gc_button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
  p->up = gc_button(SDL_CONTROLLER_BUTTON_DPAD_UP);
  p->down = gc_button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
  if (g_joy) {
    int na = SDL_JoystickNumAxes(g_joy);
    if (na > 0) p->lx = axis_unit(SDL_JoystickGetAxis(g_joy, 0));
    if (na > 1) p->ly = axis_unit(SDL_JoystickGetAxis(g_joy, 1));
    /* Also read the raw hat in case SDL's controller mapping leaves the
     * D-pad buttons unmapped. */
    if (SDL_JoystickNumHats(g_joy) > 0) {
      Uint8 hat = SDL_JoystickGetHat(g_joy, 0);
      p->left |= (hat & SDL_HAT_LEFT) ? 1 : 0;
      p->right |= (hat & SDL_HAT_RIGHT) ? 1 : 0;
      p->up |= (hat & SDL_HAT_UP) ? 1 : 0;
      p->down |= (hat & SDL_HAT_DOWN) ? 1 : 0;
    }
  }
}

static void read_joystick(PadBits *p) {
  /* Raw A30 pad layout (non-GameController fallback, SDL positional order):
   * 0=bottom (printed B), 1=right (printed A), 2=left (printed Y), 3=top
   * (printed X), 4=L1, 5=R1, 6=Select, 7=Start; hat 0 is the D-pad; axes
   * 0/1 the single stick, 4/5 the rear triggers. */
  int nb = SDL_JoystickNumButtons(g_joy);
  int na = SDL_JoystickNumAxes(g_joy);
#define JB(n) (n < nb && SDL_JoystickGetButton(g_joy, (n)) ? 1 : 0)
  p->cancel = JB(0);  /* printed B, bottom */
  p->confirm = JB(1); /* printed A, right */
  p->special = JB(2); /* printed Y, left */
  p->attack = JB(3);  /* printed X, top */
  p->l1 = JB(4);
  p->r1 = JB(5);
  p->select = JB(6);
  p->start = JB(7);
  p->exit_now = JB(8);
#undef JB
  if (na > 4) {
    int v = (int)SDL_JoystickGetAxis(g_joy, 4);
    p->l2 = v > 16384 || v < -16384;
  }
  if (na > 5) {
    int v = (int)SDL_JoystickGetAxis(g_joy, 5);
    p->r2 = v > 16384 || v < -16384;
  }
  if (SDL_JoystickNumHats(g_joy) > 0) {
    Uint8 hat = SDL_JoystickGetHat(g_joy, 0);
    p->left = (hat & SDL_HAT_LEFT) ? 1 : 0;
    p->right = (hat & SDL_HAT_RIGHT) ? 1 : 0;
    p->up = (hat & SDL_HAT_UP) ? 1 : 0;
    p->down = (hat & SDL_HAT_DOWN) ? 1 : 0;
  }
  if (na > 0) p->lx = axis_unit(SDL_JoystickGetAxis(g_joy, 0));
  if (na > 1) p->ly = axis_unit(SDL_JoystickGetAxis(g_joy, 1));
}

static void read_keyboard(PadBits *p, const Uint8 *k) {
  if (!k)
    return;
#define KEY(sc) (k[(sc)] != 0)
  p->left |= KEY(SDL_SCANCODE_LEFT);
  p->right |= KEY(SDL_SCANCODE_RIGHT);
  p->up |= KEY(SDL_SCANCODE_UP);
  p->down |= KEY(SDL_SCANCODE_DOWN);
  p->confirm |= KEY(SDL_SCANCODE_SPACE);   /* printed A, right */
  p->cancel |= KEY(SDL_SCANCODE_LCTRL);    /* printed B, bottom */
  p->attack |= KEY(SDL_SCANCODE_X);        /* printed X, top */
  p->special |= KEY(SDL_SCANCODE_C) || KEY(SDL_SCANCODE_LALT); /* printed Y */
  p->l1 |= KEY(SDL_SCANCODE_TAB);
  p->l2 |= KEY(SDL_SCANCODE_E);
  p->r1 |= KEY(SDL_SCANCODE_BACKSPACE);
  p->r2 |= KEY(SDL_SCANCODE_T);
  p->start |= KEY(SDL_SCANCODE_RETURN) || KEY(SDL_SCANCODE_KP_ENTER);
  p->select |= KEY(SDL_SCANCODE_RCTRL);
  p->exit_now |= KEY(SDL_SCANCODE_ESCAPE) || KEY(SDL_SCANCODE_HOME);
#undef KEY
}

/* ------------------------------------------------------------- injection */

typedef struct {
  int confirm, cancel, attack, special, l1, r1, start, select;
} KeyState;

static KeyState g_keys;       /* last injected button state */
static float g_axis[2] = {0.0f, 0.0f};
static int g_hat_x, g_hat_y;  /* last injected hat position (-1..1) */

static void inject_buttons(const PadBits *p) {
  if (!g_nat.on_pad_down || !g_nat.on_pad_up)
    return;
  struct { int now; int was; int code; } b[] = {
    { p->confirm, g_keys.confirm, RCR_KEYCODE_BUTTON_A },
    { p->cancel, g_keys.cancel, RCR_KEYCODE_BUTTON_B },
    { p->attack, g_keys.attack, RCR_KEYCODE_BUTTON_X },
    { p->special, g_keys.special, RCR_KEYCODE_BUTTON_Y },
    { p->l1, g_keys.l1, RCR_KEYCODE_BUTTON_L1 },
    { p->r1, g_keys.r1, RCR_KEYCODE_BUTTON_R1 },
    { p->start, g_keys.start, RCR_KEYCODE_MENU },
    { p->select, g_keys.select, RCR_KEYCODE_BACK },
  };
  for (unsigned i = 0; i < sizeof b / sizeof b[0]; i++) {
    if (b[i].now && !b[i].was) {
      if (b[i].code == RCR_KEYCODE_MENU || b[i].code == RCR_KEYCODE_BACK)
        g_nat.on_key_down(b[i].code);
      else
        g_nat.on_pad_down(0, b[i].code);
    } else if (!b[i].now && b[i].was) {
      if (b[i].code == RCR_KEYCODE_MENU || b[i].code == RCR_KEYCODE_BACK)
        g_nat.on_key_up(b[i].code);
      else
        g_nat.on_pad_up(0, b[i].code);
    }
  }
  g_keys.confirm = p->confirm;
  g_keys.cancel = p->cancel;
  g_keys.attack = p->attack;
  g_keys.special = p->special;
  g_keys.l1 = p->l1;
  g_keys.r1 = p->r1;
  g_keys.start = p->start;
  g_keys.select = p->select;
}

static void inject_dpad(const PadBits *p) {
  if (!g_nat.on_hat)
    return;
  /* Android_OnHat(device, hat_id, x, y): x/y are -1..1, not a hat mask. */
  int x = p->right ? 1 : (p->left ? -1 : 0);
  int y = p->down ? 1 : (p->up ? -1 : 0);
  if (x != g_hat_x || y != g_hat_y) {
    g_nat.on_hat(0, 0, x, y);
    g_hat_x = x;
    g_hat_y = y;
  }
}

static void inject_stick(const PadBits *p) {
  if (!g_nat.on_joy)
    return;
  float lx = p->lx, ly = p->ly;
  if (lx > -STICK_DEADZONE && lx < STICK_DEADZONE) lx = 0.0f;
  if (ly > -STICK_DEADZONE && ly < STICK_DEADZONE) ly = 0.0f;
  if (lx != g_axis[0] || ly != g_axis[1]) {
    /* SDL y grows downward on Android; the engine expects SDL convention
     * (up = -1), which is what the host joystick already reports. */
    g_nat.on_joy(0, 0, lx);
    g_nat.on_joy(0, 1, ly);
    g_axis[0] = lx;
    g_axis[1] = ly;
  }
}

/* The engine's virtual pad axes 4/5 are SDL's left/right trigger axes.
 * Send them every tick: before the engine opens its GameController,
 * Android_OnJoy drops events (device->joystick == NULL), and a one-shot
 * rest value would be lost, leaving raw axes at 0 -> trigger 16384 ->
 * permanently pressed. */
static void inject_triggers(const PadBits *p) {
  if (!g_nat.on_joy)
    return;
  g_nat.on_joy(0, 4, p->l2 ? 1.0f : -1.0f);
  g_nat.on_joy(0, 5, p->r2 ? 1.0f : -1.0f);
}

static void register_joystick(void) {
  if (g_joystick_registered || !g_nat.add_joystick)
    return;
  /* The engine's static SDL creates joystick device 0 from this call; the
   * OnPadDown/OnJoy/OnHat injectors look the device up by id.
   *
   * Android_AddJoystick(device_id, name, is_accel, nbuttons, naxes, nhats,
   * nballs). The counts must be real: the engine's SDL_JoystickOpen mallocs
   * nbuttons*1 + naxes*2 + nhats*1 + nballs*8 bytes from them, and garbage
   * here produced a ~17M-axis / ~116M-ball joystick (34 MB + 885 MB mallocs).
   * 21 buttons covers every index the engine's key-code table maps to
   * (max 19); 6 axes covers stick (0/1) + triggers (4/5); 1 hat = d-pad. */
  g_nat.add_joystick(0, "A30 Virtual Pad", 0, 21, 6, 1, 0);
  g_joystick_registered = 1;
  rcr_log("[input] registered virtual joystick 0 'A30 Virtual Pad' "
          "(21 btn / 6 axis / 1 hat)");
}

/* --------------------------------------------------------------- lifecycle */

static void close_pad(void) {
  if (g_gc) {
    SDL_GameControllerClose(g_gc);
    g_gc = NULL;
    g_joy = NULL;
  } else if (g_joy) {
    SDL_JoystickClose(g_joy);
    g_joy = NULL;
  }
  g_connected = 0;
}

static void open_pad(void) {
  if (g_connected)
    return;
  int count = SDL_NumJoysticks();
  if (count <= 0)
    return;
  for (int i = 0; i < count; i++) {
    if (!SDL_IsGameController(i))
      continue;
    g_gc = SDL_GameControllerOpen(i);
    if (!g_gc)
      continue;
    g_joy = SDL_GameControllerGetJoystick(g_gc);
    g_connected = 1;
    rcr_log("[input] game controller '%s' (SDL index %d)",
            SDL_GameControllerName(g_gc), i);
    return;
  }
  for (int i = 0; i < count; i++) {
    g_joy = SDL_JoystickOpen(i);
    if (!g_joy)
      continue;
    g_connected = 1;
    rcr_log("[input] joystick '%s' (SDL index %d, %d buttons, %d axes, %d hats)",
            SDL_JoystickName(g_joy), i, SDL_JoystickNumButtons(g_joy),
            SDL_JoystickNumAxes(g_joy), SDL_JoystickNumHats(g_joy));
    return;
  }
}

int rcr_input_init(void) {
  close_pad();
  if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0)
    rcr_log("[input] SDL controller init: %s (keyboard fallback only)",
            SDL_GetError());
  g_keyboard_force = getenv("A30_KEYBOARD") != NULL;
  if (!g_keyboard_force)
    open_pad();
  open_home_watch();
  memset(&g_keys, 0, sizeof g_keys);
  g_axis[0] = g_axis[1] = 0.0f;
  g_hat_x = g_hat_y = 0;
  g_joystick_registered = 0;
  g_inited = 1;
  rcr_log("[input] A30 mapping: stick=move/steer, d-pad=hat, A(right)=confirm, "
          "B(bottom)=cancel, X(top)=attack, Y(left)=special, L1/R1=rear "
          "shoulders, L2/R2=analog trigger axes (rest -1.0), Start=pause, "
          "Select=map, Home/Esc=quit; keys Space/LCtrl/X/C/Return");
  return 1;
}

void rcr_input_shutdown(void) {
  close_pad();
  close_home_watch();
  g_inited = 0;
}

static void request_exit(const char *reason) {
  if (g_exit_requested)
    return;
  rcr_log("[input] exit requested (%s)", reason);
  g_exit_requested = 1;
  g_exit_ms = mono_ms();
  if (g_nat.native_quit)
    g_nat.native_quit(g_jni_env, g_activity_obj);
}

static void *rcr_input_thread_main(void *unused) {
  (void)unused;
  rcr_input_thread();
  return NULL;
}

void rcr_input_thread(void) {
  if (!g_inited)
    return;
  int probe = getenv("A30_PAD_PROBE") != NULL;
  unsigned tick = 0;
  int last_hat = -1;
  while (g_running) {
    if (g_exit_requested) {
      if (!g_exit_ms)
        g_exit_ms = mono_ms();
      if (mono_ms() - g_exit_ms > 2000) {
        rcr_log("[input] engine did not exit after quit; forcing exit");
        _exit(0);
      }
      usleep(1000000u / RCR_INPUT_HZ);
      continue;
    }
    SDL_PumpEvents();

    /* window close on the host side is a quit request too */
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
      if (ev.type == SDL_QUIT) {
        rcr_log("[input] host window quit event");
        request_exit("host window close");
      }
    }
    if (g_exit_requested)
      continue;

    if (g_connected && g_joy && !SDL_JoystickGetAttached(g_joy)) {
      rcr_log("[input] controller disconnected");
      close_pad();
    }
    if (!g_connected && !g_keyboard_force && (++tick % 250u) == 0u)
      open_pad();

    PadBits p;
    memset(&p, 0, sizeof p);
    if (g_gc)
      read_gamecontroller(&p);
    else if (g_joy)
      read_joystick(&p);
    read_keyboard(&p, SDL_GetKeyboardState(NULL));
    if (poll_home_button())
      p.exit_now = 1;

    register_joystick();
    inject_buttons(&p);
    inject_dpad(&p);
    inject_stick(&p);
    inject_triggers(&p);

    if (probe && (tick % 125u) == 0u) {
      static int last_btn[16] = {-1};
      if (g_gc)
        for (int b = 0; b < 16; b++) {
          int now = SDL_GameControllerGetButton(g_gc, (SDL_GameControllerButton)b);
          if (now != last_btn[b]) {
            last_btn[b] = now;
            rcr_log("[padprobe] gc button %d -> %d", b, now);
          }
        }
      static int last_axis[8] = {-9999};
      if (g_joy) {
        int na = SDL_JoystickNumAxes(g_joy);
        for (int a = 0; a < na && a < 8; a++) {
          int now = (int)SDL_JoystickGetAxis(g_joy, a);
          if ((now > 2000 || now < -2000) &&
              (last_axis[a] < -2000 || last_axis[a] > 2000 ||
               (now > 0) != (last_axis[a] > 0)))
            rcr_log("[padprobe] joy axis %d -> %d", a, now);
          last_axis[a] = now;
        }
      }
      int hat = (p.up ? 0x10 : 0) | (p.right ? 0x20 : 0) |
                (p.down ? 0x40 : 0) | (p.left ? 0x80 : 0);
      if (hat != last_hat) {
        last_hat = hat;
        rcr_log("[padprobe] dpad hat -> 0x%x", hat);
      }
    }

    if (p.exit_now)
      request_exit("Home/Esc/Guide");

    usleep(1000000u / RCR_INPUT_HZ);
  }
  rcr_log("[input] platform thread done");
}

int rcr_input_start_thread(void) {
  if (g_thread_started)
    return 1;
  if (pthread_create(&g_thread, NULL, rcr_input_thread_main, NULL) != 0)
    return 0;
  g_thread_started = 1;
  return 1;
}

void rcr_input_join_thread(void) {
  if (g_thread_started) {
    g_running = 0;
    pthread_join(g_thread, NULL);
    g_thread_started = 0;
  }
}