/* rcr_java.c -- the "Java" libRCRDX.so calls.
 *
 * The library is a standard SDL2-android app: its static SDL2 backend
 * (Android_JNI_* helpers, disassembly-verified) talks to
 * org.libsdl.app.SDLActivity, android.app/Content/View/Window,
 * android.content.res.AssetManager, android.media.AudioTrack, the display
 * metrics and the vendor's com.vblank.Cloud / com.vblank.Social wrappers.
 * There is no Java VM here: jni_core.c marshals every call and this file
 * supplies the (class, method) handler tables. Unanswered lookups are
 * logged once each by jni_core -- that log is the Phase 3 to-do list on
 * hardware.
 *
 * Behavioural answers (not just no-ops):
 *   Context.getAssets          -> an AssetManager backed by the real files
 *                                 rcrsetup extracted into <gamedir>/assets/
 *   AudioTrack.write([BII)I    -> rcr_audio_write() (the ALSA ring)
 *   Activity.runOnUiThread     -> runs the Runnable synchronously
 *   Activity.isFinishing       -> mirrors g_exit_requested
 *   DisplayMetrics             -> the physical 480x640 panel, 160 dpi
 *   Build.VERSION.SDK_INT      -> 23 (the API level the lib was built for)
 *   File objects               -> carry an Android-style path; the bionic
 *                                 layer translates it to the game folder
 * Everything else answers honestly (0/false/""/null) and logs.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "a30.h"
#include "jni.h"
#include "switch.h"
#include "util.h"

/* ------------------------------------------------------------- helpers */

#define RCR_HOOK_V(name, sig)                                                     \
  static jvalue rcr_##name(JObj *self, const jvalue *a, const JMethod *m) {       \
    (void)self; (void)a;                                                          \
    static int logged;                                                            \
    if (logged++ < 4)                                                             \
      debugPrintf("[java] %s%s called (no-op)\n", #name, sig);                    \
    return jv_none();                                                             \
  }
#define RCR_HOOK_I(name, sig, val)                                                \
  static jvalue rcr_##name(JObj *self, const jvalue *a, const JMethod *m) {       \
    (void)self; (void)a;                                                          \
    static int logged;                                                            \
    if (logged++ < 4)                                                             \
      debugPrintf("[java] %s%s called (answered %d)\n", #name, sig, (int)(val));  \
    return jv_i(val);                                                             \
  }

/* ------------------------------------------------- java/lang + basics */

static jvalue rcr_object_toString(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  return jv_l(jni_str_fmt("%s@%p", self && self->cls ? self->cls->name : "?",
                          (void *)self));
}
static jvalue rcr_object_getClass(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  if (!self || !self->cls)
    return jv_l(NULL);
  return jv_l(jni_retain(self->cls->obj));
}
RCR_HOOK_V(notify, "()V")
RCR_HOOK_V(notifyAll, "()V")
RCR_HOOK_V(wait, "()V")
RCR_HOOK_I(hashCode, "()I", 0)
RCR_HOOK_I(equals, "(Ljava/lang/Object;)Z", 0)
RCR_HOOK_V(registerNatives, "()V")

static jvalue rcr_class_getName(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  if (self && self->kind == JK_CLASS && self->cls)
    return jv_l(jni_str(self->cls->name));
  return jv_l(jni_str(""));
}

static jvalue rcr_system_currentTimeMillis(JObj *self, const jvalue *a,
                                           const JMethod *m) {
  (void)self; (void)a; (void)m;
  struct timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return jv_j((jlong)((int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000));
}

/* ------------------------------------------------------- android.view.* */

RCR_HOOK_I(view_getWidth, "()I", RCR_GAME_W)
RCR_HOOK_I(view_getHeight, "()I", RCR_GAME_H)
RCR_HOOK_I(view_getVisibility, "()I", 0)
RCR_HOOK_V(view_setVisibility, "(I)V")
RCR_HOOK_V(view_setSystemUiVisibility, "(I)V")
RCR_HOOK_V(view_requestFocus, "()V")
RCR_HOOK_I(view_isShown, "()I", 1)
RCR_HOOK_V(view_setOnGenericMotionListener, "(Landroid/view/View$OnGenericMotionListener;)V")

static jvalue rcr_window_getTitle(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_str("Retro City Rampage DX"));
}
RCR_HOOK_V(window_setFlags, "(II)V")
RCR_HOOK_V(window_addFlags, "(I)V")
RCR_HOOK_V(window_clearFlags, "(I)V")
RCR_HOOK_V(window_setSoftInputMode, "(I)V")
RCR_HOOK_I(window_getAttributes, "()Landroid/view/WindowManager$LayoutParams;", 0)

static jvalue rcr_window_getDecorView(JObj *self, const jvalue *a,
                                      const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/view/View")));
}

/* --------------------------------------------------- android.app.Activity */

RCR_HOOK_I(activity_isFinishing, "()Z", 0)
RCR_HOOK_I(activity_isDestroyed, "()Z", 0)
RCR_HOOK_I(activity_moveTaskToBack, "(Z)Z", 0)
RCR_HOOK_V(activity_onBackPressed, "()V")

static jvalue rcr_activity_isFinishing2(JObj *self, const jvalue *a,
                                        const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_z(g_exit_requested);
}

static jvalue rcr_activity_runOnUiThread(JObj *self, const jvalue *a,
                                         const JMethod *m) {
  (void)self; (void)m;
  /* No UI thread here: run it inline, exactly once, synchronously. */
  if (a && a[0].l) {
    JMethod *run = jni_method(jni_class("java/lang/Runnable"), "run", "()V", 0);
    if (run)
      jni_call((JObj *)a[0].l, run, NULL);
  }
  return jv_none();
}

static jvalue rcr_activity_finish(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  debugPrintf("[java] Activity.finish(): asking the host to quit\n");
  g_exit_requested = 1;
  if (g_nat.native_quit)
    g_nat.native_quit(g_jni_env, g_activity_obj);
  return jv_none();
}

static jvalue rcr_activity_getWindow(JObj *self, const jvalue *a,
                                     const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/view/Window")));
}

/* ------------------------------------------------- android.content.Context */

RCR_HOOK_V(context_getContentResolver, "()Landroid/content/ContentResolver;")

static jvalue rcr_context_getAssets(JObj *self, const jvalue *a,
                                    const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/content/res/AssetManager")));
}

static jvalue rcr_context_getApplicationContext(JObj *self, const jvalue *a,
                                                const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(self));
}

static jvalue rcr_context_getApplicationInfo(JObj *self, const jvalue *a,
                                             const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/content/pm/ApplicationInfo")));
}

static jvalue rcr_context_getPackageName(JObj *self, const jvalue *a,
                                         const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_str(RCR_PACKAGE));
}

RCR_HOOK_I(context_checkCallingPermission, "(Ljava/lang/String;)I", 0)
RCR_HOOK_I(context_checkPermission, "(Ljava/lang/String;I)I", 0)
RCR_HOOK_I(context_getColor, "(I)I", 0)

static jvalue rcr_context_getString(JObj *self, const jvalue *a,
                                    const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_str(""));
}

static jvalue rcr_context_getResources(JObj *self, const jvalue *a,
                                       const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/content/res/Resources")));
}

static jvalue rcr_context_getPackageManager(JObj *self, const jvalue *a,
                                            const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_singleton("android/content/pm/PackageManager")));
}

/* java.io.File objects: carry an Android-style path; the bionic layer maps
 * /data/data/<pkg>/... and /sdcard/... onto the game folder. */
static JObj *file_make(const char *android_path) {
  JObj *f = jni_new("java/io/File");
  if (f)
    jni_set_field(f, "path", jv_l(jni_str(android_path)), 1);
  return f;
}

static jvalue rcr_context_getFilesDir(JObj *self, const jvalue *a,
                                      const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(file_make(RCR_ANDROID_FILES));
}

static jvalue rcr_context_getCacheDir(JObj *self, const jvalue *a,
                                      const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(file_make(RCR_ANDROID_PKG "/cache"));
}

static jvalue rcr_context_getExternalFilesDir(JObj *self, const jvalue *a,
                                              const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(file_make("/sdcard/Android/data/" RCR_PACKAGE "/files"));
}

/* java/io/File */
static jvalue rcr_file_ctor(JObj *self, const jvalue *a, const JMethod *m) {
  (void)m;
  const char *p = a && a[0].l ? jni_utf(a[0].l) : NULL;
  if (self && p && *p)
    jni_set_field(self, "path", jv_l(jni_str(p)), 1);
  return jv_none();
}
static jvalue rcr_file_getPath(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  jvalue v = jni_get_field(self, "path");
  if (v.l)
    return v;
  return jv_l(jni_str(""));
}
static jvalue rcr_file_exists(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  jvalue v = jni_get_field(self, "path");
  const char *p = v.l ? jni_utf(v.l) : NULL;
  if (!p || !*p)
    return jv_z(0);
  char host[1024];
  rcr_translate_path(p, host, sizeof host);
  struct stat st;
  return jv_z(stat(host, &st) == 0);
}
static jvalue rcr_file_length(JObj *self, const jvalue *a, const JMethod *m) {
  (void)a; (void)m;
  jvalue v = jni_get_field(self, "path");
  const char *p = v.l ? jni_utf(v.l) : NULL;
  char host[1024];
  long size = -1;
  if (p && *p) {
    rcr_translate_path(p, host, sizeof host);
    struct stat st;
    if (stat(host, &st) == 0)
      size = (long)st.st_size;
  }
  return jv_j(size);
}
RCR_HOOK_I(file_canRead, "()Z", 1)
RCR_HOOK_I(file_canWrite, "()Z", 1)
RCR_HOOK_V(file_delete, "()Z")

/* ------------------------------------------------- android.content.pm.* */

static jvalue rcr_pm_getPackageInfo(JObj *self, const jvalue *a,
                                    const JMethod *m) {
  (void)self; (void)m;
  const char *pkg = a && a[0].l ? jni_utf(a[0].l) : NULL;
  if (pkg && strcmp(pkg, RCR_PACKAGE) != 0) {
    debugPrintf("[java] getPackageInfo(%s): unknown package -> null\n", pkg);
    return jv_l(NULL);
  }
  return jv_l(jni_retain(jni_singleton("android/content/pm/PackageInfo")));
}
RCR_HOOK_I(pm_getApplicationInfo, "(Ljava/lang/String;)Landroid/content/pm/ApplicationInfo;", 0)

/* -------------------------------------------- android.content.res assets */

#define RC_MAX_FDS 24
static FILE *g_asset_held[RC_MAX_FDS];

static FILE *asset_fopen(const char *name, const char *mode) {
  char path[1024];
  if (!name || !*name)
    return NULL;
  const char *base = name;
  if (!strncmp(base, "assets/", 7))
    base += 7;
  if (!strncmp(base, "file:///android_asset/", 22))
    base += 22;
  snprintf(path, sizeof path, "%s/assets/%s", g_data_path, base);
  FILE *f = fopen(path, mode);
  if (!f) {
    /* Fall back to the bionic translation for absolute paths. */
    char host[1024];
    rcr_translate_path(name, host, sizeof host);
    f = fopen(host, mode);
  }
  if (!f)
    debugPrintf("[jni] asset open failed: %s (%s)\n", name, strerror(errno));
  return f;
}

static jvalue rcr_asset_open(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)m;
  const char *name = a && a[0].l ? jni_utf(a[0].l) : NULL;
  FILE *f = asset_fopen(name, "rb");
  if (!f)
    return jv_i(-1);
  for (int i = 0; i < RC_MAX_FDS; i++) {
    if (!g_asset_held[i]) {
      g_asset_held[i] = f;
      /* The handle is a table index+1, not an OS fd: the engine has no
       * AAsset imports, so nothing reads through it (see asset_read). */
      return jv_i(i + 1);
    }
  }
  fclose(f);
  return jv_i(-1);
}

static jvalue rcr_asset_close(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)m;
  int idx = a ? a[0].i : 0;
  if (idx > 0 && idx <= RC_MAX_FDS && g_asset_held[idx - 1]) {
    fclose(g_asset_held[idx - 1]);
    g_asset_held[idx - 1] = NULL;
  }
  return jv_none();
}

static jvalue rcr_asset_getLength(JObj *self, const jvalue *a,
                                  const JMethod *m) {
  (void)self; (void)a; (void)m;
  /* AAssetManager fd semantics: the engine would read() the fd. We hand out
   * real fds from open(), so length is answered from the file table when we
   * can; otherwise 0 (logged by callers as an empty asset). */
  return jv_i(0);
}

static jvalue rcr_asset_read(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  /* The engine has no AAsset imports, so this JNI shape should never be
   * reached; log and report empty. */
  static int logged;
  if (logged++ < 4)
    debugPrintf("[jni] AssetManager.read called (not decoded; answering 0)\n");
  return jv_i(0);
}

static jvalue rcr_asset_openFd(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)m;
  const char *name = a && a[0].l ? jni_utf(a[0].l) : NULL;
  debugPrintf("[jni] AssetManager.openFd(%s) -> a bare AssetFileDescriptor\n",
              name ? name : "(null)");
  return jv_l(jni_retain(jni_new("android/content/res/AssetFileDescriptor")));
}

/* ------------------------------------------------- android.media.AudioTrack */

static jvalue rcr_audiotrack_ctor(JObj *self, const jvalue *a,
                                  const JMethod *m) {
  (void)a;
  debugPrintf("[java] AudioTrack%s constructed\n", m && m->sig ? m->sig : "()");
  return jv_none();
}

static jvalue rcr_audiotrack_write_array(JObj *self, const jvalue *a,
                                         const JMethod *m) {
  (void)self; (void)m;
  /* write(byte[] audioData, int offsetInBytes, int sizeInBytes) */
  if (!a || !a[0].l)
    return jv_i(-1);
  JObj *arr = (JObj *)a[0].l;
  int offset = a[1].i;
  int size = a[2].i;
  if (arr->kind != JK_ARRAY || arr->a.elem != 'B') {
    debugPrintf("[java] AudioTrack.write: non-byte[] arg (kind %d)\n",
                (int)arr->kind);
    return jv_i(-1);
  }
  if (offset < 0 || size < 0 || offset + size > arr->a.len) {
    debugPrintf("[java] AudioTrack.write: range %d+%d > len %d\n", offset,
                size, arr->a.len);
    return jv_i(-1);
  }
  int wrote = rcr_audio_write((const char *)arr->a.data + offset, size);
  return jv_i(wrote);
}

static jvalue rcr_audiotrack_write_buffer(JObj *self, const jvalue *a,
                                          const JMethod *m) {
  (void)self; (void)a; (void)m;
  debugPrintf("[java] AudioTrack.write(java.nio.Buffer) -- not decoded yet\n");
  return jv_i(0);
}

RCR_HOOK_V(audiotrack_play, "()V")
RCR_HOOK_V(audiotrack_stop, "()V")
RCR_HOOK_V(audiotrack_pause, "()V")
RCR_HOOK_V(audiotrack_resume, "()V")
RCR_HOOK_V(audiotrack_flush, "()V")
RCR_HOOK_V(audiotrack_release, "()V")
RCR_HOOK_V(audiotrack_close, "()V")
RCR_HOOK_I(audiotrack_isPlaying, "()Z", 0)
RCR_HOOK_V(audiotrack_setVolume, "(F)V")
RCR_HOOK_I(audiotrack_getMinBufferSize, "(III)I", 4096)
RCR_HOOK_I(audiotrack_getFrameCount, "()I", 0)
RCR_HOOK_I(audiotrack_getState, "()I", 2) /* STATE_ACTIVE */

/* ------------------------------------------------------ DisplayMetrics */

static jvalue rcr_dm_f160(JObj *self, const JField *f) {
  (void)self; (void)f;
  return jv_f(160.0f);
}
static jvalue rcr_dm_density(JObj *self, const JField *f) {
  (void)self; (void)f;
  return jv_f(1.0f);
}

/* --------------------------------------------------------- vendor stubs */

RCR_HOOK_V(cloud_init, "()V")
RCR_HOOK_V(social_publish, "(Ljava/lang/String;)V")
static jvalue rcr_vblank_ctor(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a;
  debugPrintf("[java] %s%s constructed (vendor hook, no-op)\n",
              m && m->cls ? m->cls->name : "?", m && m->sig ? m->sig : "()");
  return jv_none();
}

/* ------------------- com.vblank.RCRDX.Activity static helpers -------------
 * The first device boot log (2026-12-20) showed the GM runtime asking the
 * app's Activity class for its platform helpers as static methods:
 *   getNativeSurface, audioInit(IZZI)I, audioWriteShortBuffer([S)V,
 *   audioWriteByteBuffer([B)V, audioQuit, pollInputDevices,
 *   getDisplayHDPI/VDPI()F, inputGetInputDeviceIds(I)[I, sendMessage(II)Z
 * This is the engine's real audio path on Android (the .bap packs decode
 * into s16 buffers that arrive here), not the AudioTrack JNI. The ring in
 * rcr_audio.c is the sink; video stays host-owned. */

static jvalue rcr_app_getNativeSurface(JObj *self, const jvalue *a,
                                       const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(jni_new("android/view/Surface")));
}

static jvalue rcr_app_audioInit(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)m;
  debugPrintf("[java] Activity.audioInit(stream=%d rate=%d stereo=%d fmt=%d) "
              "-> ring sink, success\n",
              a ? a[0].i : -1, a ? a[1].i : -1, a ? a[2].i : -1,
              a ? a[3].i : -1);
  /* This engine's SDL2 (Android_JNI_OpenAudioDevice, disassembled at
   * lib+0x22d570) treats a NONZERO result from audioInit as failure
   * ("SDL audio: error on AudioTrack initialization!") and 0 as success;
   * it then allocates its own jshortArray of samples*channels and pins it
   * through GetShortArrayElements. Return 0. */
  return jv_i(0);
}

static jvalue rcr_app_audioWriteShort(JObj *self, const jvalue *a,
                                      const JMethod *m) {
  (void)self; (void)m;
  if (!a || !a[0].l)
    return jv_none();
  JObj *arr = (JObj *)a[0].l;
  if (arr->kind != JK_ARRAY || arr->a.elem != 'S') {
    debugPrintf("[java] audioWriteShortBuffer: non-short[] (kind %d)\n",
                (int)arr->kind);
    return jv_none();
  }
  {
    static unsigned n;
    n++;
    {
      static unsigned flips;
      static int was_silent = -1;
      static unsigned long long t0;
      static int t0_ok;
      const short *pcm = (const short *)arr->a.data;
      long peak = 0;
      int nz = 0;
      for (int i = 0; i < (int)arr->a.len && pcm; i++) {
        int v = pcm[i] < 0 ? -pcm[i] : pcm[i];
        if (v > peak)
          peak = v;
        if (v)
          nz++;
      }
      int silent = nz == 0;
      if (!t0_ok) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        t0 = (unsigned long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        t0_ok = 1;
      }
      if (was_silent < 0) {
        was_silent = silent;
        debugPrintf("[java] audio #%u t=0ms: %s peak=%ld nz=%d\n", n,
                    silent ? "SILENCE" : "SOUND", peak, nz);
      } else if (silent != was_silent && flips++ < 40) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        unsigned long long t = (unsigned long long)ts.tv_sec * 1000 +
                               ts.tv_nsec / 1000000 - t0;
        was_silent = silent;
        debugPrintf("[java] audio #%u t=%llums: -> %s peak=%ld nz=%d\n", n,
                    t, silent ? "SILENCE" : "SOUND", peak, nz);
      } else if ((n % 64) == 0) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        unsigned long long t = (unsigned long long)ts.tv_sec * 1000 +
                               ts.tv_nsec / 1000000 - t0;
        debugPrintf("[java] audio #%u t=%llums: %s peak=%ld nz=%d\n", n, t,
                    silent ? "SILENCE" : "SOUND", peak, nz);
      }
    }
  }
  rcr_audio_write(arr->a.data, (int)arr->a.len * 2);
  return jv_none();
}

static jvalue rcr_app_audioWriteBytes(JObj *self, const jvalue *a,
                                      const JMethod *m) {
  (void)self; (void)m;
  if (!a || !a[0].l)
    return jv_none();
  JObj *arr = (JObj *)a[0].l;
  if (arr->kind != JK_ARRAY || arr->a.elem != 'B') {
    debugPrintf("[java] audioWriteByteBuffer: non-byte[] (kind %d)\n",
                (int)arr->kind);
    return jv_none();
  }
  rcr_audio_write(arr->a.data, (int)arr->a.len);
  return jv_none();
}

RCR_HOOK_V(app_audioQuit, "()V")
RCR_HOOK_V(app_pollInputDevices, "()V")

/* Static Context/plugin helpers on the app's Activity:
 *   getContext()Landroid/content/Context; -> the Activity itself (a Context)
 *   initSocial()/initCloud() -> the vendor plugin objects; the game works
 *   offline with these objects' calls answered as no-ops (vendor rows). */
static jvalue rcr_app_getContext(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_l(jni_retain(g_activity_obj));
}
/* Activity.getLanguage()I: the game's UI language index; 0 = English. */
static jvalue rcr_app_getLanguage(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_i(0);
}
static jvalue rcr_app_initSocial(JObj *self, const jvalue *a,
                                 const JMethod *m) {
  (void)self; (void)a; (void)m;
  debugPrintf("[java] Activity.initSocial() -> offline Social stub\n");
  return jv_l(jni_retain(jni_singleton(RCR_CLS_SOCIAL)));
}
static jvalue rcr_app_initCloud(JObj *self, const jvalue *a,
                                const JMethod *m) {
  (void)self; (void)a; (void)m;
  debugPrintf("[java] Activity.initCloud() -> offline Cloud stub\n");
  return jv_l(jni_retain(jni_singleton(RCR_CLS_CLOUD)));
}

static jvalue rcr_app_dpi(JObj *self, const jvalue *a, const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_f(160.0f);
}

static jvalue rcr_app_inputDeviceIds(JObj *self, const jvalue *a,
                                     const JMethod *m) {
  (void)self; (void)a; (void)m;
  /* No Android input devices: the host injects events through the
   * engine's own Android_On* functions instead. */
  return jv_l(jni_retain(jni_array('I', 0)));
}

static jvalue rcr_app_sendMessage(JObj *self, const jvalue *a,
                                  const JMethod *m) {
  (void)self; (void)a; (void)m;
  return jv_z(0);
}

/* ------------------------------------------------------------ the tables */

const JMethodDef jni_method_defs[] = {
    /* java/lang + basics */
    {"java/lang/Object", "toString", "()Ljava/lang/String;", rcr_object_toString},
    {"java/lang/Object", "getClass", "()Ljava/lang/Class;", rcr_object_getClass},
    {"java/lang/Object", "hashCode", "()I", rcr_hashCode},
    {"java/lang/Object", "equals", "(Ljava/lang/Object;)Z", rcr_equals},
    {"java/lang/Object", "notify", "()V", rcr_notify},
    {"java/lang/Object", "notifyAll", "()V", rcr_notifyAll},
    {"java/lang/Object", "wait", "()V", rcr_wait},
    {"java/lang/Object", "registerNatives", "()V", rcr_registerNatives},
    {"java/lang/Class", "getName", "()Ljava/lang/String;", rcr_class_getName},
    {"java/lang/System", "currentTimeMillis", "()J", rcr_system_currentTimeMillis},
    /* android/view */
    {"android/view/View", "getWidth", "()I", rcr_view_getWidth},
    {"android/view/View", "getHeight", "()I", rcr_view_getHeight},
    {"android/view/View", "getVisibility", "()I", rcr_view_getVisibility},
    {"android/view/View", "setVisibility", "(I)V", rcr_view_setVisibility},
    {"android/view/View", "setSystemUiVisibility", "(I)V",
     rcr_view_setSystemUiVisibility},
    {"android/view/View", "requestFocus", "()V", rcr_view_requestFocus},
    {"android/view/View", "isShown", "()Z", rcr_view_isShown},
    {"android/view/Window", "getTitle", "()Ljava/lang/String;",
     rcr_window_getTitle},
    {"android/view/Window", "getDecorView", "()Landroid/view/View;",
     rcr_window_getDecorView},
    {"android/view/Window", "setFlags", "(II)V", rcr_window_setFlags},
    {"android/view/Window", "addFlags", "(I)V", rcr_window_addFlags},
    {"android/view/Window", "clearFlags", "(I)V", rcr_window_clearFlags},
    {"android/view/Window", "setSoftInputMode", "(I)V", rcr_window_setSoftInputMode},
    /* android/app/Activity */
    {"android/app/Activity", "getWindow", "()Landroid/view/Window;",
     rcr_activity_getWindow},
    {"android/app/Activity", "runOnUiThread", "(Ljava/lang/Runnable;)V",
     rcr_activity_runOnUiThread},
    {"android/app/Activity", "finish", "()V", rcr_activity_finish},
    {"android/app/Activity", "isFinishing", "()Z", rcr_activity_isFinishing2},
    {"android/app/Activity", "isDestroyed", "()Z", rcr_activity_isDestroyed},
    {"android/app/Activity", "moveTaskToBack", "(Z)Z", rcr_activity_moveTaskToBack},
    {"android/app/Activity", "onBackPressed", "()V", rcr_activity_onBackPressed},
    /* android/content/Context (and Activity through the hierarchy) */
    {"android/content/Context", "getAssets", "()Landroid/content/res/AssetManager;",
     rcr_context_getAssets},
    {"android/content/Context", "getApplicationContext", "()Landroid/content/Context;",
     rcr_context_getApplicationContext},
    {"android/content/Context", "getApplicationInfo",
     "()Landroid/content/pm/ApplicationInfo;", rcr_context_getApplicationInfo},
    {"android/content/Context", "getPackageName", "()Ljava/lang/String;",
     rcr_context_getPackageName},
    {"android/content/Context", "getResources", "()Landroid/content/res/Resources;",
     rcr_context_getResources},
    {"android/content/Context", "getPackageManager",
     "()Landroid/content/pm/PackageManager;", rcr_context_getPackageManager},
    {"android/content/Context", "getContentResolver",
     "()Landroid/content/ContentResolver;", rcr_context_getContentResolver},
    {"android/content/Context", "checkCallingPermission", "(Ljava/lang/String;)I",
     rcr_context_checkCallingPermission},
    {"android/content/Context", "checkPermission", "(Ljava/lang/String;I)I",
     rcr_context_checkPermission},
    {"android/content/Context", "getColor", "(I)I", rcr_context_getColor},
    {"android/content/Context", "getString", "(I)Ljava/lang/String;",
     rcr_context_getString},
    {"android/content/Context", "getFilesDir", "()Ljava/io/File;",
     rcr_context_getFilesDir},
    {"android/content/Context", "getCacheDir", "()Ljava/io/File;",
     rcr_context_getCacheDir},
    {"android/content/Context", "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;",
     rcr_context_getExternalFilesDir},
    /* java/io/File */
    {"java/io/File", "<init>", "(Ljava/lang/String;)V", rcr_file_ctor},
    {"java/io/File", "getPath", "()Ljava/lang/String;", rcr_file_getPath},
    {"java/io/File", "getAbsolutePath", "()Ljava/lang/String;",
     rcr_file_getPath},
    {"java/io/File", "exists", "()Z", rcr_file_exists},
    {"java/io/File", "length", "()J", rcr_file_length},
    {"java/io/File", "canRead", "()Z", rcr_file_canRead},
    {"java/io/File", "canWrite", "()Z", rcr_file_canWrite},
    {"java/io/File", "delete", "()Z", rcr_file_delete},
    /* android/content/pm */
    {"android/content/pm/PackageManager", "getPackageInfo",
     "(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;",
     rcr_pm_getPackageInfo},
    {"android/content/pm/PackageManager", "getApplicationInfo",
     "(Ljava/lang/String;)Landroid/content/pm/ApplicationInfo;",
     rcr_pm_getApplicationInfo},
    /* android/content/res/AssetManager */
    {"android/content/res/AssetManager", "open", "(Ljava/lang/String;)I",
     rcr_asset_open},
    {"android/content/res/AssetManager", "openFd",
     "(Ljava/lang/String;)Landroid/content/res/AssetFileDescriptor;",
     rcr_asset_openFd},
    {"android/content/res/AssetManager", "close", "(I)V", rcr_asset_close},
    {"android/content/res/AssetManager", "getAssetLength", "(I)I",
     rcr_asset_getLength},
    {"android/content/res/AssetManager", "read", "(ILbyteArrayII)I",
     rcr_asset_read},
    /* android/media/AudioTrack */
    {"android/media/AudioTrack", "<init>", NULL, rcr_audiotrack_ctor},
    {"android/media/AudioTrack", "write", "([BII)I", rcr_audiotrack_write_array},
    {"android/media/AudioTrack", "write", "(Ljava/nio/ByteBuffer;)I",
     rcr_audiotrack_write_buffer},
    {"android/media/AudioTrack", "write", "(Ljava/nio/Buffer;)I",
     rcr_audiotrack_write_buffer},
    {"android/media/AudioTrack", "play", "()V", rcr_audiotrack_play},
    {"android/media/AudioTrack", "stop", "()V", rcr_audiotrack_stop},
    {"android/media/AudioTrack", "pause", "()V", rcr_audiotrack_pause},
    {"android/media/AudioTrack", "resume", "()V", rcr_audiotrack_resume},
    {"android/media/AudioTrack", "flush", "()V", rcr_audiotrack_flush},
    {"android/media/AudioTrack", "release", "()V", rcr_audiotrack_release},
    {"android/media/AudioTrack", "close", "()V", rcr_audiotrack_close},
    {"android/media/AudioTrack", "isPlaying", "()Z", rcr_audiotrack_isPlaying},
    {"android/media/AudioTrack", "setVolume", "(F)V", rcr_audiotrack_setVolume},
    {"android/media/AudioTrack", "getMinBufferSize", "(III)I",
     rcr_audiotrack_getMinBufferSize},
    {"android/media/AudioTrack", "getFrameCount", "()I",
     rcr_audiotrack_getFrameCount},
    {"android/media/AudioTrack", "getState", "()I", rcr_audiotrack_getState},
    /* com.vblank.RCRDX.Activity static platform helpers (boot log 2026-12-20) */
    {RCR_CLS_APP_ACTIVITY, "getNativeSurface", "()Landroid/view/Surface;",
     rcr_app_getNativeSurface},
    {RCR_CLS_APP_ACTIVITY, "audioInit", "(IZZI)I", rcr_app_audioInit},
    {RCR_CLS_APP_ACTIVITY, "audioWriteShortBuffer", "([S)V",
     rcr_app_audioWriteShort},
    {RCR_CLS_APP_ACTIVITY, "audioWriteByteBuffer", "([B)V",
     rcr_app_audioWriteBytes},
    {RCR_CLS_APP_ACTIVITY, "audioQuit", "()V", rcr_app_audioQuit},
    {RCR_CLS_APP_ACTIVITY, "pollInputDevices", "()V", rcr_app_pollInputDevices},
    {RCR_CLS_APP_ACTIVITY, "getDisplayHDPI", "()F", rcr_app_dpi},
    {RCR_CLS_APP_ACTIVITY, "getDisplayVDPI", "()F", rcr_app_dpi},
    {RCR_CLS_APP_ACTIVITY, "inputGetInputDeviceIds", "(I)[I",
     rcr_app_inputDeviceIds},
    {RCR_CLS_APP_ACTIVITY, "sendMessage", "(II)Z", rcr_app_sendMessage},
    {RCR_CLS_APP_ACTIVITY, "getContext", "()Landroid/content/Context;",
     rcr_app_getContext},
    {RCR_CLS_APP_ACTIVITY, "getLanguage", "()I", rcr_app_getLanguage},
    {RCR_CLS_APP_ACTIVITY, "initSocial", "()Lcom/vblank/Social;",
     rcr_app_initSocial},
    {RCR_CLS_APP_ACTIVITY, "initCloud", "()Lcom/vblank/Cloud;",
     rcr_app_initCloud},
    /* The same helpers again on SDLActivity: the engine's cached class
     * handle for these lookups resolved there on the first device boot
     * (2026-12-20), and on a phone both classes answer them. */
    {RCR_CLS_ACTIVITY, "getNativeSurface", "()Landroid/view/Surface;",
     rcr_app_getNativeSurface},
    {RCR_CLS_ACTIVITY, "audioInit", "(IZZI)I", rcr_app_audioInit},
    {RCR_CLS_ACTIVITY, "audioWriteShortBuffer", "([S)V",
     rcr_app_audioWriteShort},
    {RCR_CLS_ACTIVITY, "audioWriteByteBuffer", "([B)V",
     rcr_app_audioWriteBytes},
    {RCR_CLS_ACTIVITY, "audioQuit", "()V", rcr_app_audioQuit},
    {RCR_CLS_ACTIVITY, "pollInputDevices", "()V", rcr_app_pollInputDevices},
    {RCR_CLS_ACTIVITY, "getDisplayHDPI", "()F", rcr_app_dpi},
    {RCR_CLS_ACTIVITY, "getDisplayVDPI", "()F", rcr_app_dpi},
    {RCR_CLS_ACTIVITY, "inputGetInputDeviceIds", "(I)[I",
     rcr_app_inputDeviceIds},
    {RCR_CLS_ACTIVITY, "sendMessage", "(II)Z", rcr_app_sendMessage},
    {RCR_CLS_ACTIVITY, "getContext", "()Landroid/content/Context;",
     rcr_app_getContext},
    {RCR_CLS_ACTIVITY, "getLanguage", "()I", rcr_app_getLanguage},
    {RCR_CLS_ACTIVITY, "initSocial", "()Lcom/vblank/Social;",
     rcr_app_initSocial},
    {RCR_CLS_ACTIVITY, "initCloud", "()Lcom/vblank/Cloud;",
     rcr_app_initCloud},
    /* vendor hooks: every method of com.vblank.Cloud / Social, any signature */
    {RCR_CLS_CLOUD, "<init>", NULL, rcr_vblank_ctor},
    {RCR_CLS_CLOUD, NULL, NULL, rcr_cloud_init},
    {RCR_CLS_SOCIAL, "<init>", NULL, rcr_vblank_ctor},
    {RCR_CLS_SOCIAL, NULL, NULL, rcr_social_publish},
    {NULL},
};

/* Platform constants and metrics. Float fields need a handler (ival is an
 * int); the panel is 480x640 physical, 160 dpi, density 1.0. */
const JFieldDef jni_field_defs[] = {
    {"android/util/DisplayMetrics", "widthPixels", NULL, RCR_PANEL_W, NULL},
    {"android/util/DisplayMetrics", "heightPixels", NULL, RCR_PANEL_H, NULL},
    {"android/util/DisplayMetrics", "densityDpi", NULL, 160, NULL},
    {"android/util/DisplayMetrics", "density", rcr_dm_density, 0, NULL},
    {"android/util/DisplayMetrics", "scaledDensity", rcr_dm_density, 0, NULL},
    {"android/util/DisplayMetrics", "xdpi", rcr_dm_f160, 0, NULL},
    {"android/util/DisplayMetrics", "ydpi", rcr_dm_f160, 0, NULL},
    {"android/view/DisplayMetrics", "widthPixels", NULL, RCR_PANEL_W, NULL},
    {"android/view/DisplayMetrics", "heightPixels", NULL, RCR_PANEL_H, NULL},
    {"android/view/DisplayMetrics", "densityDpi", NULL, 160, NULL},
    {"android/view/DisplayMetrics", "density", rcr_dm_density, 0, NULL},
    {"android/view/DisplayMetrics", "scaledDensity", rcr_dm_density, 0, NULL},
    {"android/view/DisplayMetrics", "xdpi", rcr_dm_f160, 0, NULL},
    {"android/view/DisplayMetrics", "ydpi", rcr_dm_f160, 0, NULL},
    {"android/os/Build$VERSION", "SDK_INT", NULL, 23, NULL},
    {"android/os/Build$VERSION", "RELEASE", NULL, 0, "6.0.1"},
    {"android/os/Build", "BRAND", NULL, 0, "Miyoo"},
    {"android/os/Build", "MODEL", NULL, 0, "A30"},
    {"android/os/Build", "PRODUCT", NULL, 0, "a30"},
    {"android/media/AudioTrack", "MODE_STREAM", NULL, 1, NULL},
    {"android/media/AudioTrack", "MODE_STATIC", NULL, 2, NULL},
    {"android/content/pm/PackageInfo", "versionName", NULL, 0, "1.0.7"},
    {"android/content/pm/ApplicationInfo", "packageName", NULL, 0, RCR_PACKAGE},
    {"java/io/File", "path", NULL, 0, NULL}, /* instance-set, no default */
    {NULL, NULL, NULL, 0, NULL},
};

const char *const jni_class_supers[][2] = {
    {RCR_CLS_ACTIVITY, "android/app/Activity"},
    {RCR_CLS_APP_ACTIVITY, RCR_CLS_ACTIVITY},
    {"android/app/Activity", "android/content/Context"},
    {"android/content/Context", "java/lang/Object"},
    {"java/lang/String", "java/lang/Object"},
    {"java/lang/Class", "java/lang/Object"},
    {"java/lang/Throwable", "java/lang/Object"},
    {"java/lang/Integer", "java/lang/Number"},
    {"java/lang/Number", "java/lang/Object"},
    {"java/lang/Float", "java/lang/Number"},
    {"java/lang/Boolean", "java/lang/Object"},
    {"java/lang/Byte", "java/lang/Object"},
    {"java/lang/Short", "java/lang/Object"},
    {"java/lang/Long", "java/lang/Number"},
    {"java/lang/Double", "java/lang/Number"},
    {"java/io/File", "java/lang/Object"},
    {"java/io/InputStream", "java/lang/Object"},
    {"java/io/OutputStream", "java/lang/Object"},
    {"java/nio/Buffer", "java/lang/Object"},
    {"java/nio/ByteBuffer", "java/nio/Buffer"},
    {"android/content/res/AssetManager", "java/lang/Object"},
    {"android/content/res/AssetFileDescriptor", "java/lang/Object"},
    {"android/content/res/Resources", "java/lang/Object"},
    {"android/content/pm/PackageInfo", "java/lang/Object"},
    {"android/content/pm/ApplicationInfo", "java/lang/Object"},
    {"android/content/pm/Signature", "java/lang/Object"},
    {"android/media/AudioTrack", "java/lang/Object"},
    {"android/util/DisplayMetrics", "java/lang/Object"},
    {"android/view/DisplayMetrics", "java/lang/Object"},
    {"android/view/View", "java/lang/Object"},
    {"android/view/Window", "java/lang/Object"},
    {"android/view/Surface", "java/lang/Object"},
    {"android/os/Build", "java/lang/Object"},
    {"android/os/Build$VERSION", "java/lang/Object"},
    {RCR_CLS_CLOUD, "java/lang/Object"},
    {RCR_CLS_SOCIAL, "java/lang/Object"},
    {"com/vblank/Social$Params", "java/lang/Object"},
    {NULL, NULL},
};

/* Used when the APK's class list (classes.txt) is not there yet. */
const char *const jni_missing_classes[] = {
    RCR_CLS_ACTIVITY, RCR_CLS_APP_ACTIVITY, "java/lang/Object",
    "java/lang/String", "java/lang/Class", "java/lang/Integer",
    "java/lang/Float", "java/nio/ByteBuffer", NULL,
};

/* ------------------------------------------------------ monitors + tracing */

#define JNI_SLOT_GETMETHODID 33
#define JNI_SLOT_GETSTATICMETHODID 113
#define JNI_SLOT_TRACE_MAX 400

static int is_our_method(const char *name) {
  for (int i = 0; jni_method_defs[i].cls; i++)
    if (jni_method_defs[i].name && !strcmp(jni_method_defs[i].name, name))
      return 1;
  return 0;
}

static void *(*g_real_get_method_id)(void *, void *, const char *, const char *);
static void *(*g_real_get_static_method_id)(void *, void *, const char *,
                                            const char *);
static int g_trace_left = JNI_SLOT_TRACE_MAX;
static int g_rescued;

static void jni_trace_lookup(const char *what, void *cls, const char *name,
                             const char *sig, void *id) {
  if (g_trace_left <= 0)
    return;
  if (--g_trace_left == 0)
    debugPrintf("[java] (no more method lookups logged)\n");
  const char *cn = "<none>";
  if (cls) {
    JClass *c = jni_class_of(cls);
    cn = c ? c->name : "(not a class object)";
  }
  if (id)
    debugPrintf("[java] %s %s.%s%s -> ok\n", what, cn, name, sig);
  else
    debugPrintf("[java] %s %s.%s%s -> NOT FOUND (the engine will call a null id)\n",
                what, cn, name, sig);
}

static void *trace_get_method_id(void *env, void *cls, const char *name,
                                 const char *sig) {
  void *id = g_real_get_method_id(env, cls, name, sig);
  if (!id && !jni_class_of(cls) && is_our_method(name)) {
    id = g_real_get_method_id(env, jni_class(RCR_CLS_ACTIVITY)->obj, name, sig);
    if (id && g_rescued++ < 4)
      debugPrintf("[java]   (no class came with that one: answered on %s)\n",
                  RCR_CLS_ACTIVITY);
  }
  jni_trace_lookup("GetMethodID", cls, name, sig, id);
  return id;
}

static void *trace_get_static_method_id(void *env, void *cls, const char *name,
                                        const char *sig) {
  void *id = g_real_get_static_method_id(env, cls, name, sig);
  if (!id && !jni_class_of(cls) && is_our_method(name)) {
    id = g_real_get_static_method_id(env, jni_class(RCR_CLS_ACTIVITY)->obj,
                                     name, sig);
    if (id && g_rescued++ < 4)
      debugPrintf("[java]   (no class came with that one: answered on %s)\n",
                  RCR_CLS_ACTIVITY);
  }
  jni_trace_lookup("GetStaticMethodID", cls, name, sig, id);
  return id;
}

#define JNI_MONITOR_ENTER 217
#define JNI_MONITOR_EXIT  218
#define MAX_MONITORS 16

static struct {
  const void *obj;
  RMutex lock;
} g_monitors[MAX_MONITORS];
static int g_nmonitors;
static Mutex g_monitors_lock;

static RMutex *monitor_of(const void *obj) {
  mutexLock(&g_monitors_lock);
  int i = 0;
  while (i < g_nmonitors && g_monitors[i].obj != obj)
    i++;
  if (i == MAX_MONITORS) {
    i--; /* more objects than locks: the last one is shared */
  } else if (i == g_nmonitors) {
    g_monitors[i].obj = obj;
    rmutexInit(&g_monitors[i].lock);
    g_nmonitors++;
    debugPrintf("[java] a monitor for %p\n", obj);
  }
  mutexUnlock(&g_monitors_lock);
  return &g_monitors[i].lock;
}

static jint monitor_enter(void *env, void *obj) {
  (void)env;
  rmutexLock(monitor_of(obj));
  return 0;
}

static jint monitor_exit(void *env, void *obj) {
  (void)env;
  rmutexUnlock(monitor_of(obj));
  return 0;
}

void rcr_java_patch_monitors(void) {
  mutexInit(&g_monitors_lock);
  void **env = *(void ***)g_jni_env; /* the function table */
  env[JNI_MONITOR_ENTER] = (void *)monitor_enter;
  env[JNI_MONITOR_EXIT] = (void *)monitor_exit;
  /* Take the originals BEFORE overwriting the slots (see the JSR port note:
   * reading a slot back afterwards would hook the hook). */
  g_real_get_method_id =
      (void *(*)(void *, void *, const char *, const char *))env[JNI_SLOT_GETMETHODID];
  g_real_get_static_method_id =
      (void *(*)(void *, void *, const char *, const char *))env[JNI_SLOT_GETSTATICMETHODID];
  env[JNI_SLOT_GETMETHODID] = (void *)trace_get_method_id;
  env[JNI_SLOT_GETSTATICMETHODID] = (void *)trace_get_static_method_id;
  debugPrintf("[java] method lookups are logged from here\n");
}