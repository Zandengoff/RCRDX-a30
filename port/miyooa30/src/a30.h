/* a30.h -- shared interface for the Retro City Rampage DX Miyoo A30 host.
 *
 * The host is a normal 32-bit ARM hard-float Linux program. The game's
 * armeabi-v7a libRCRDX.so is a soft-float bionic library with a static SDL2
 * (org.libsdl.app.SDLActivity) and the GameMaker-derived RCR runtime behind
 * it; so_util.c loads it and imports_a30.c binds every symbol it leaves
 * undefined. Only the engine<->host boundaries that pass float/double need
 * thunks (gl_thunks.c); everything else is bionic ABI (bionic_a30.c).
 *
 * Boot (disassembly-verified, 2026-12-20):
 *   JNI_OnLoad(JavaVM*, NULL)                    caches the VM, pthread key
 *   Java_org_libsdl_app_SDLActivity_nativeInit(env, thiz, String[] args)
 *     -> SDL_Android_Init, builds argv, calls SDL_main(argc, argv) and
 *        BLOCKS until the game exits
 *   SDL_main -> NESSystem::PreInit, SDLTest_CommonCreateState(argv, 48),
 *   SDLTest_CommonInit (window/GL/audio via the static SDL -- hooked in
 *   rcr_bridge.c to the host window/context/present), FileIO/FilePackage
 *   (game data), Render_Init, the game loop.
 *
 * Input is injected into the engine's static SDL through its exported
 * Android_On* event functions (signatures verified by disassembly):
 *   Android_OnPadDown(int device_id, int key_code)   key_code 4..203 -> button
 *   Android_OnPadUp(int device_id, int key_code)
 *   Android_OnJoy(int device_id, int axis, float value)
 *   Android_OnHat(int device_id, int hat, int value, int extra)
 *   Android_OnKeyDown(int key_code) / Android_OnKeyUp(int key_code)
 *   Android_AddJoystick(int device_id, const char *name)
 * Exit goes through Java_org_libsdl_app_SDLActivity_nativeQuit, which posts
 * SDL_QUIT + an app event and wakes the wait semaphore.
 */
#ifndef RCR_A30_H
#define RCR_A30_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <SDL2/SDL.h>

#include "jni.h"
#include "so_util.h"

#define RCR_PACKAGE "com.vblank.RCRDX"
#define RCR_ANDROID_PKG "/data/data/" RCR_PACKAGE
#define RCR_ANDROID_FILES RCR_ANDROID_PKG "/files"
/* The engine is armeabi-v7a SOFT-FLOAT (AAPCS): float/double arguments and
 * returns travel in the general-purpose registers (or on the stack).  The
 * host and its system libraries are hard-float (AAPCS-VFP, s0-s15 / d0-d7).
 * Any host function the engine calls, or host-to-engine call, that passes a
 * float/double by value must be declared with this attribute so GCC uses
 * the base PCS on that side of the boundary; inside it calls the hard-float
 * implementation normally. */
#ifndef SOFTFP
#define SOFTFP __attribute__((pcs("aapcs")))
#endif
typedef void (*rcr_on_joy_fn)(int device_id, int axis, float value) SOFTFP;
/* The app's own Java class: the GM runtime reaches its audio, input,
 * display-density and surface helpers as static methods on it. */
#define RCR_CLS_APP_ACTIVITY "com/vblank/RCRDX/Activity"
#define RCR_LIBRARY "libRCRDX.so"
#define RCR_CLS_ACTIVITY "org/libsdl/app/SDLActivity"
#define RCR_CLS_CLOUD "com/vblank/Cloud"
#define RCR_CLS_SOCIAL "com/vblank/Social"

/* The A30 panel is physically 480x640; the game renders 640x480 landscape
 * and a30_present rotates it onto the panel. */
#define RCR_GAME_W 640
#define RCR_GAME_H 480
#define RCR_PANEL_W 480
#define RCR_PANEL_H 640

/* Android keycodes used for input injection ( KeyEvent constants). */
enum {
  RCR_KEYCODE_BACK = 4,
  RCR_KEYCODE_DPAD_UP = 19,
  RCR_KEYCODE_DPAD_DOWN = 20,
  RCR_KEYCODE_DPAD_LEFT = 21,
  RCR_KEYCODE_DPAD_RIGHT = 22,
  RCR_KEYCODE_MENU = 82,
  RCR_KEYCODE_BUTTON_A = 96,
  RCR_KEYCODE_BUTTON_B = 97,
  RCR_KEYCODE_BUTTON_X = 99,
  RCR_KEYCODE_BUTTON_Y = 100,
  RCR_KEYCODE_BUTTON_L1 = 102,
  RCR_KEYCODE_BUTTON_R1 = 103,
  RCR_KEYCODE_BUTTON_L2 = 104,
  RCR_KEYCODE_BUTTON_R2 = 105,
};

/* Engine entry points resolved with so_symbol() after loading. */
typedef struct RcrNative {
  /* lifecycle (Java_org_libsdl_app_SDLActivity_*) */
  int (*native_init)(void *env, void *thiz, void *args);
  void (*native_quit)(void *env, void *thiz);
  void (*native_pause)(void *env, void *thiz);
  void (*native_resume)(void *env, void *thiz);
  /* SDL2-android event injectors (exported C functions) */
  void (*on_pad_down)(int device_id, int key_code);
  void (*on_pad_up)(int device_id, int key_code);
  rcr_on_joy_fn on_joy;
  /* Android_OnHat(device_id, hat_id, x, y): x/y are -1..1 (SDL's Android
   * backend builds the hat bitmask itself), not an SDL_HAT_* bitmask. */
  void (*on_hat)(int device_id, int hat_id, int x, int y);
  /* SDL2-android event injectors (exported C functions).
   * Android_AddJoystick(device_id, name, is_accel, nbuttons, naxes, nhats,
   * nballs) -- verified against the engine's own call in SDL_SYS_JoystickInit
   * (accelerometer: 0x80000000, "Android Accelerometer", 1, 0, 3, 0, 0) and
   * the Java_org_libsdl_app_SDLActivity_nativeAddJoystick bridge. Passing only
   * two arguments leaves the counts as stack garbage -> gigantic mallocs. */
  void (*on_key_down)(int key_code);
  void (*on_key_up)(int key_code);
  void (*add_joystick)(int device_id, const char *name, int is_accel,
                       int nbuttons, int naxes, int nhats, int nballs);
  /* SDL bootstrap */
  int (*jni_on_load)(void *vm, void *reserved);
} RcrNative;

extern RcrNative g_nat;
extern so_module g_mod;
extern char g_data_path[512];
extern void *g_activity_cls;   /* the org/libsdl/app/SDLActivity class object */
extern JObj *g_activity_obj;   /* one instance every native gets as receiver */
extern volatile int g_running;
extern volatile int g_exit_requested;
extern SDL_Window *g_window;
extern SDL_GLContext g_gl_ctx;
extern int g_memlog;
void rcr_memtrace_dump(void);

/* log.c */
void rcr_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void rcr_log_set_quiet(int quiet);
void rcr_log_flush(void);
void rcr_fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));

/* config.c: a tiny config.ini plus environment overrides. */
int rcr_config_bool(const char *section, const char *key, int def);
int rcr_config_int(const char *section, const char *key, int def);
float rcr_config_float(const char *section, const char *key, float def);
const char *rcr_config_text(const char *section, const char *key, const char *def);
int rcr_config_load(const char *root);

/* bionic_a30.c */
const char *rcr_data_base(void);
const char *rcr_translate_path(const char *path, char *out, size_t cap);
void rcr_bionic_init(void);
int rcr_bionic_stat(const char *path, void *out);
void *rcr_bionic_opendir(const char *path);
void *rcr_bionic_readdir(void *dir);
int rcr_bionic_closedir(void *dir);
int rcr_bionic_open(const char *path, int flags, ...);
int rcr_bionic_close(int fd);
FILE *rcr_bionic_fopen(const char *path, const char *mode);
int rcr_bionic_mkdir(const char *path, unsigned mode);
int rcr_bionic_remove(const char *path);
void *rcr_bionic_mmap(void *addr, size_t len, int prot, int flags, int fd, long off);
int rcr_bionic_munmap(void *addr, size_t len);
void *rcr_bionic_malloc(size_t n);
void rcr_bionic_free(void *p);
void *rcr_bionic_realloc(void *p, size_t n);
void *rcr_bionic_calloc(size_t n, size_t s);
int rcr_bionic_fflush(FILE *f);
int rcr_bionic_fclose(FILE *f);
size_t rcr_bionic_fread(void *p, size_t s, size_t n, FILE *f);
size_t rcr_bionic_fwrite(const void *p, size_t s, size_t n, FILE *f);
int rcr_bionic_fseek(FILE *f, long off, int whence);
long rcr_bionic_ftell(FILE *f);
int rcr_bionic_fputc(int c, FILE *f);
char *rcr_bionic_fgets(char *s, int size, FILE *f);
int rcr_bionic_fputs(const char *s, FILE *f);
int rcr_bionic_fprintf(FILE *f, const char *fmt, ...);
int rcr_bionic_puts(const char *s);
int rcr_bionic_abort(void);
int rcr_bionic_raise(int sig);
void *rcr_bionic_memset(void *d, int c, size_t n);
void *rcr_bionic_memcpy(void *d, const void *s, size_t n);
void *rcr_bionic_memmove(void *d, const void *s, size_t n);
int rcr_bionic_memcmp(const void *a, const void *b, size_t n);
void *rcr_bionic_memchr(const void *p, int c, size_t n);
char *rcr_bionic_strcat(char *d, const char *s);
char *rcr_bionic_strchr(const char *s, int c);
int rcr_bionic_strcmp(const char *a, const char *b);
char *rcr_bionic_strcpy(char *d, const char *s);
size_t rcr_bionic_strlen(const char *s);
int rcr_bionic_strncmp(const char *a, const char *b, size_t n);
char *rcr_bionic_strrchr(const char *s, int c);
int rcr_bionic_strcasecmp(const char *a, const char *b);
char *rcr_bionic_strerror(int err);
int rcr_bionic_toupper(int c);
size_t rcr_bionic_strlcpy(char *d, const char *s, size_t cap);
size_t rcr_bionic_strlcat(char *d, const char *s, size_t cap);
int rcr_bionic_clock_gettime(int clk, void *ts);
long rcr_bionic_time(long *t);
void *rcr_bionic_localtime(const long *t);
unsigned rcr_bionic_sleep(unsigned seconds);
long rcr_bionic_lrand48(void);
void rcr_bionic_qsort(void *base, size_t n, size_t size,
                      int (*cmp)(const void *, const void *));
char *rcr_bionic_getcwd(char *buf, size_t size);
int rcr_bionic_chdir(const char *path);

/* bionic ctype tables (old-bionic header semantics; see bionic_a30.c). */
extern const char *rcr_bionic_ctype;        /* -> 257-byte char table */
extern const short *rcr_bionic_tolower_tab; /* -> 257-entry short table */
extern const short *rcr_bionic_toupper_tab; /* -> 257-entry short table */
void rcr_bionic_ctype_init(void);

/* C++/bionic data symbols and odds and ends used by the engine. */
extern char rcr_sf_fake[];
extern FILE *rcr_stderr_fake;
extern int rcr_stack_chk_guard;
int rcr_cxa_guard_acquire(long *g);
void rcr_cxa_guard_release(long *g);
void rcr_cxa_guard_abort(long *g);
void rcr_cxa_pure_virtual(void);
void *rcr_operator_new(unsigned size);
void *rcr_operator_new_array(unsigned size);
void rcr_operator_delete(void *p);
void rcr_operator_delete_array(void *p);
void rcr_stack_chk_fail(void);
void *rcr_unwind_find_exidx(void *pc, int *count);
int rcr_aeabi_atexit(void (*fn)(void *), void *arg, void *dso);
int rcr_android_log_print(int prio, const char *tag, const char *fmt, ...);
int rcr_android_log_write(int prio, const char *tag, const char *text);
void *rcr_cxa_begin_cleanup(void *cleanup);
void rcr_cxa_call_unexpected(void *exc);
int rcr_cxa_type_match(const void *exp, const void *comp, int *result);
void *rcr_aeabi_memclr(void *d, size_t n);
void *rcr_aeabi_memcpy(void *d, const void *s, size_t n);
void *rcr_aeabi_memmove(void *d, const void *s, size_t n);
void *rcr_aeabi_memset(void *d, size_t n, int c);
void *rcr_anative_window_from_surface(void *env, void *surface);
int rcr_anative_window_set_buffers_geometry(void *win, int w, int h, int usage);
int rcr_anative_window_release(void *win);

/* bionic pthread/sem/attr ABI (4-byte slots, glibc object behind each). */
int rcr_pthread_mutex_init(void **m, const void *attr);
int rcr_pthread_mutex_destroy(void **m);
int rcr_pthread_mutex_lock(void **m);
int rcr_pthread_mutex_trylock(void **m);
int rcr_pthread_mutex_unlock(void **m);
int rcr_pthread_mutexattr_init(void **a);
int rcr_pthread_mutexattr_destroy(void **a);
int rcr_pthread_mutexattr_settype(void **a, int type);
int rcr_pthread_cond_init(void **c, const void *attr);
int rcr_pthread_cond_destroy(void **c);
int rcr_pthread_cond_wait(void **c, void **m);
int rcr_pthread_cond_timedwait(void **c, void **m, const void *abstime);
int rcr_pthread_cond_signal(void **c);
int rcr_pthread_cond_broadcast(void **c);
int rcr_pthread_attr_init(void **a);
int rcr_pthread_attr_destroy(void **a);
int rcr_pthread_attr_setdetachstate(void **a, int state);
int rcr_pthread_attr_setstacksize(void **a, size_t size);
int rcr_pthread_create(unsigned *tid, const void *attr, void *(*fn)(void *), void *arg);
void rcr_pthread_exit(void *ret) __attribute__((noreturn));
unsigned rcr_pthread_self(void);
int rcr_pthread_join(unsigned tid, void **retval);
int rcr_pthread_detach(unsigned tid);
int rcr_pthread_getschedparam(unsigned tid, int *policy, void *param);
int rcr_pthread_setschedparam(unsigned tid, int policy, const void *param);
int rcr_pthread_key_create(unsigned *key, void (*dtor)(void *));
int rcr_pthread_key_delete(unsigned key);
void *rcr_pthread_getspecific(unsigned key);
int rcr_pthread_setspecific(unsigned key, const void *v);
int rcr_b_sem_init(void *sem, int pshared, unsigned value);
int rcr_b_sem_destroy(void *sem);
int rcr_b_sem_wait(void *sem);
int rcr_b_sem_trywait(void *sem);
int rcr_b_sem_post(void *sem);
int rcr_b_sem_getvalue(void *sem, int *value);
int rcr_b_setjmp(void *env);
void rcr_b_longjmp(void *env, int value) __attribute__((noreturn));
int rcr_b_sigsetjmp(void *env, int savemask);
void rcr_b_siglongjmp(void *env, int value) __attribute__((noreturn));

/* abi thunks for libm and GL (gl_thunks.c) */
float rcr_acosf(float x);
float rcr_asinf(float x);
float rcr_atanf(float x);
float rcr_atan2f(float y, float x);
float rcr_ceilf(float x);
float rcr_cosf(float x);
float rcr_floorf(float x);
float rcr_logf(float x);
float rcr_powf(float x, float y);
float rcr_sinf(float x);
float rcr_sqrtf(float x);
float rcr_tanf(float x);
double rcr_acos(double x);
double rcr_asin(double x);
double rcr_atan(double x);
double rcr_atan2(double y, double x);
double rcr_ceil(double x);
double rcr_cos(double x);
double rcr_exp(double x);
double rcr_floor(double x);
double rcr_ldexp(double x, int exp);
double rcr_log_d(double x);
double rcr_modf(double x, double *ip);
double rcr_pow(double x, double y);
double rcr_scalbn(double x, int exp);
double rcr_sin(double x);
double rcr_sqrt(double x);
double rcr_tan(double x);
double rcr_strtod(const char *s, char **end);

/* gl_thunks.c */
void rcr_gl_init(void);
void rcr_gl_bind_framebuffer(unsigned target, unsigned fbo);
void rcr_gl_bind_framebuffer_oes(unsigned target, unsigned fbo);

/* a30_present.c */
void a30_present_panel_size(int *w, int *h);
int a30_present_init(SDL_Window *window);
void a30_present_bind_framebuffer(unsigned int target, unsigned int fbo);
void a30_present_frame(void);
void a30_present_shutdown(void);

/* rcr_gl.c -- the host owns the window/context; keep it current and present. */
int rcr_egl_ensure(void);
void rcr_egl_swap(void);
/* rcr_bridge.c -- hook installation + host-side SDL window API for the
 * engine's static SDL (SDL_CreateWindow & friends are hooked to these). */
int rcr_bridge_install(so_module *module);
/* rcr_render.c -- engine SDL_Render* API on the host SDL2 renderer */
int rcr_render_install(so_module *module);
SDL_Window *rcr_host_create_window(const char *title, int x, int y, int w, int h,
                                   Uint32 flags);
void rcr_host_destroy_window(SDL_Window *w);
void *rcr_host_gl_create_context(SDL_Window *w);
void rcr_host_gl_swap(void);
int rcr_host_get_window_size(SDL_Window *w, int *ww, int *hh);
void *rcr_host_gl_get_proc_address(const char *name);
/* rcr_bridge.c file hooks (Android_JNI_File*) */
int rcr_file_open(void *rw, const char *path, const char *mode);
size_t rcr_file_read(void *handle, void *buf, size_t size, size_t count);
size_t rcr_file_write(void *handle, const void *buf, size_t size, size_t count);
int rcr_file_seek(void *handle, long off, int whence);
long rcr_file_size(void *handle);
int rcr_file_close(void *handle);

/* rcr_input.c -- A30 pad -> Android_On* injection (runs on the platform
 * thread while the engine's SDL_main blocks the main thread). */
int rcr_input_init(void);
void rcr_input_thread(void);
int rcr_input_start_thread(void);
void rcr_input_join_thread(void);
void rcr_input_shutdown(void);

/* rcr_audio.c -- ring buffer + SDL2/ALSA device; fed by the AudioTrack JNI
 * handlers in rcr_java.c. */
int rcr_audio_start(void);
void rcr_audio_stop(void);
void rcr_audio_pause(int paused);
int rcr_audio_write(const void *pcm, int bytes);
unsigned rcr_audio_rate(void);

/* rcr_java.c */
void rcr_java_patch_monitors(void);

/* rcr_icon.c -- spruceOS menu artwork from the game's own banner. */
int rcr_icon_ensure(const char *dir);

/* rcrsetup.c */
int rcr_setup_run(const char *dir);

/* imports */
extern const so_default_dynlib a30_imports[];
extern const int a30_imports_count;

#endif /* RCR_A30_H */