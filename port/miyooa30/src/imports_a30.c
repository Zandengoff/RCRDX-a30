/* imports_a30.c -- the import table for libRCRDX.so.
 *
 * libRCRDX.so is a bionic armeabi-v7a SOFT-FLOAT library: a static SDL2
 * (org.libsdl.app.SDLActivity) plus the GameMaker-derived RCR runtime, all
 * compiled with an old NDK clang. This file names one host function (or
 * object) for every symbol the .so leaves undefined, so so_resolve() can
 * bind its PLT/GOT slots. The table must match the .so's UND set exactly:
 * scripts/check-imports.sh diffs both directions: the UND set of
 * readelf -Ws libRCRDX.so (column 8, rows marked UND), with every
 * @version suffix stripped, sorted unique -- against the IMP() names.
 *
 * Sources of each binding:
 *   - rcr_bionic_* / rcr_pthread_* / rcr_b_sem_*  bionic ABI shims
 *     (bionic_a30.c, bionic_setjmp.S), declared in a30.h.
 *   - rcr_* libm and GL wrappers                  soft-float bridges
 *     (gl_thunks.c). The engine passes floats/doubles in core registers;
 *     the host and the device libGLESv2/libm are hard-float.
 *   - rcr_operator_* / rcr_cxa_*                  C++ ABI, bionic_a30.c.
 *   - _ctype_/_tolower_tab_/_toupper_tab_         old-bionic ctype tables;
 *     bound to the ADDRESS of the pointer variables (the engine loads the
 *     variable, then indexes the table it points at).
 *   - direct glibc/libm/GLES2 symbols             where the two ABIs agree;
 *     the Makefile links these (-l:libGLESv2.so.2 -lm -ldl -lpthread).
 *   - rcr_gl_bind_framebuffer[_oes]               FBO 0 is redirected to the
 *     offscreen 640x480 target a30_present rotates onto the panel.
 *
 * Verified against the 5play 1.0.7 v7a build (227 UND symbols) on
 * 2026-12-20; the official 1.0.10 arm64 build has the same data but a
 * different lib -- re-run check-imports.sh against whatever the user
 * supplies (see docs/DEVICE-TEST.md).
 */
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <sched.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <dlfcn.h>

#include <GLES2/gl2.h>

#include "a30.h"
#include "es1_proto.h"
#include "gl_thunks.h"

/* The ABI-mandated termination hooks; glibc declares these. */
extern void __cxa_finalize(void *dso);
extern int __cxa_atexit(void (*fn)(void *), void *arg, void *dso);
extern int *__errno_location(void);

#define IMP(sym, fn) { sym, (uintptr_t)(fn) }

const so_default_dynlib a30_imports[] = {
    /* ── C++ ABI / runtime support ─────────────────────────────────────── */
    IMP("_ZdaPv", rcr_operator_delete_array),
    IMP("_ZdlPv", rcr_operator_delete),
    IMP("_Znaj", rcr_operator_new_array),
    IMP("_Znwj", rcr_operator_new),
    IMP("__cxa_atexit", __cxa_atexit),
    IMP("__cxa_begin_cleanup", rcr_cxa_begin_cleanup),
    IMP("__cxa_call_unexpected", rcr_cxa_call_unexpected),
    IMP("__cxa_finalize", __cxa_finalize),
    IMP("__cxa_type_match", rcr_cxa_type_match),
    IMP("__gnu_Unwind_Find_exidx", rcr_unwind_find_exidx),

    /* ── __aeabi memory helpers (soft-float EABI builtins) ─────────────── */
    IMP("__aeabi_memclr", rcr_aeabi_memclr),
    IMP("__aeabi_memclr4", rcr_aeabi_memclr),
    IMP("__aeabi_memclr8", rcr_aeabi_memclr),
    IMP("__aeabi_memcpy", rcr_aeabi_memcpy),
    IMP("__aeabi_memcpy4", rcr_aeabi_memcpy),
    IMP("__aeabi_memcpy8", rcr_aeabi_memcpy),
    IMP("__aeabi_memmove", rcr_aeabi_memmove),
    IMP("__aeabi_memset", rcr_aeabi_memset),
    IMP("__aeabi_memset4", rcr_aeabi_memset),
    IMP("__aeabi_memset8", rcr_aeabi_memset),

    /* ── errno / stack protector / stdio data ──────────────────────────── */
    IMP("__errno", __errno_location),
    IMP("__sF", rcr_sf_fake),
    IMP("__stack_chk_fail", rcr_stack_chk_fail),
    IMP("__stack_chk_guard", &rcr_stack_chk_guard),

    /* ── old-bionic ctype tables (pointer variables; see the header note) ─ */
    IMP("_ctype_", &rcr_bionic_ctype),
    IMP("_tolower_tab_", &rcr_bionic_tolower_tab),
    IMP("_toupper_tab_", &rcr_bionic_toupper_tab),

    /* ── Android platform surface (video is host-owned; these answer
     * anything the engine's static SDL still reaches for) ───────────────── */
    IMP("ANativeWindow_fromSurface", rcr_anative_window_from_surface),
    IMP("ANativeWindow_release", rcr_anative_window_release),
    IMP("ANativeWindow_setBuffersGeometry", rcr_anative_window_set_buffers_geometry),
    IMP("__android_log_print", rcr_android_log_print),
    IMP("__android_log_write", rcr_android_log_write),

    /* ── libdl: glibc's own (the device has real libGLESv2.so/libEGL.so) ── */
    IMP("dlclose", dlclose),
    IMP("dlerror", dlerror),
    IMP("dlopen", dlopen),
    IMP("dlsym", dlsym),

    /* ── libm: soft-float bridges (gl_thunks.c) ────────────────────────── */
    IMP("acos", rcr_acos),
    IMP("asin", rcr_asin),
    IMP("atan", rcr_atan),
    IMP("atan2", rcr_atan2),
    IMP("ceil", rcr_ceil),
    IMP("ceilf", rcr_ceilf),
    IMP("cos", rcr_cos),
    IMP("cosf", rcr_cosf),
    IMP("exp", rcr_exp),
    IMP("floor", rcr_floor),
    IMP("floorf", rcr_floorf),
    IMP("ldexp", rcr_ldexp),
    IMP("log", rcr_log_d),
    IMP("pow", rcr_pow),
    IMP("sin", rcr_sin),
    IMP("sinf", rcr_sinf),
    IMP("scalbn", rcr_scalbn),
    IMP("sqrt", rcr_sqrt),
    IMP("sqrtf", rcr_sqrtf),
    IMP("tan", rcr_tan),
    IMP("tanf", rcr_tanf),
    IMP("strtod", rcr_strtod),

    /* ── libc: serviceable through the bionic shims ─────────────────────── */
    IMP("abort", rcr_bionic_abort),
    IMP("atoi", atoi),
    IMP("calloc", rcr_bionic_calloc),
    IMP("clock_gettime", rcr_bionic_clock_gettime),
    IMP("exit", exit),
    IMP("_exit", _exit),
    IMP("fclose", rcr_bionic_fclose),
    IMP("fflush", rcr_bionic_fflush),
    IMP("fgets", rcr_bionic_fgets),
    IMP("fopen", rcr_bionic_fopen),
    IMP("fprintf", rcr_bionic_fprintf),
    IMP("fputc", rcr_bionic_fputc),
    IMP("fread", rcr_bionic_fread),
    IMP("free", rcr_bionic_free),
    IMP("fseek", rcr_bionic_fseek),
    IMP("ftell", rcr_bionic_ftell),
    IMP("fwrite", rcr_bionic_fwrite),
    IMP("getenv", getenv),
    IMP("setenv", setenv),
    IMP("gettimeofday", gettimeofday),
    IMP("localtime", rcr_bionic_localtime),
    IMP("lrand48", rcr_bionic_lrand48),
    IMP("lseek", lseek),
    IMP("malloc", rcr_bionic_malloc),
    IMP("memcmp", rcr_bionic_memcmp),
    IMP("memcpy", rcr_bionic_memcpy),
    IMP("memmove", rcr_bionic_memmove),
    IMP("memset", rcr_bionic_memset),
    IMP("nanosleep", nanosleep),
    IMP("qsort", rcr_bionic_qsort),
    IMP("raise", rcr_bionic_raise),
    IMP("read", read),
    IMP("realloc", rcr_bionic_realloc),
    IMP("remove", rcr_bionic_remove),
    IMP("snprintf", snprintf),
    IMP("sprintf", sprintf),
    IMP("sscanf", sscanf),
    IMP("strcasecmp", rcr_bionic_strcasecmp),
    IMP("strcat", rcr_bionic_strcat),
    IMP("strchr", rcr_bionic_strchr),
    IMP("strcmp", rcr_bionic_strcmp),
    IMP("strcpy", rcr_bionic_strcpy),
    IMP("strdup", strdup),
    IMP("strlcat", rcr_bionic_strlcat),
    IMP("strlcpy", rcr_bionic_strlcpy),
    IMP("strlen", rcr_bionic_strlen),
    IMP("strncasecmp", strncasecmp),
    IMP("strncmp", rcr_bionic_strncmp),
    IMP("strncpy", strncpy),
    IMP("strrchr", rcr_bionic_strrchr),
    IMP("strstr", strstr),
    IMP("strtol", strtol),
    IMP("strtoll", strtoll),
    IMP("strtoul", strtoul),
    IMP("strtoull", strtoull),
    IMP("sysconf", sysconf),
    IMP("time", rcr_bionic_time),
    IMP("vsnprintf", vsnprintf),
    IMP("vsscanf", vsscanf),

    /* ── pthread / sem / sched: bionic 4-byte slot ABI (bionic_a30.c) ───── */
    IMP("pthread_attr_init", rcr_pthread_attr_init),
    IMP("pthread_attr_setdetachstate", rcr_pthread_attr_setdetachstate),
    IMP("pthread_attr_setstacksize", rcr_pthread_attr_setstacksize),
    IMP("pthread_cond_broadcast", rcr_pthread_cond_broadcast),
    IMP("pthread_cond_destroy", rcr_pthread_cond_destroy),
    IMP("pthread_cond_init", rcr_pthread_cond_init),
    IMP("pthread_cond_signal", rcr_pthread_cond_signal),
    IMP("pthread_cond_timedwait", rcr_pthread_cond_timedwait),
    IMP("pthread_cond_wait", rcr_pthread_cond_wait),
    IMP("pthread_create", rcr_pthread_create),
    IMP("pthread_detach", rcr_pthread_detach),
    IMP("pthread_getschedparam", rcr_pthread_getschedparam),
    IMP("pthread_getspecific", rcr_pthread_getspecific),
    IMP("pthread_join", rcr_pthread_join),
    IMP("pthread_key_create", rcr_pthread_key_create),
    IMP("pthread_mutexattr_init", rcr_pthread_mutexattr_init),
    IMP("pthread_mutexattr_settype", rcr_pthread_mutexattr_settype),
    IMP("pthread_mutex_destroy", rcr_pthread_mutex_destroy),
    IMP("pthread_mutex_init", rcr_pthread_mutex_init),
    IMP("pthread_mutex_lock", rcr_pthread_mutex_lock),
    IMP("pthread_mutex_trylock", rcr_pthread_mutex_trylock),
    IMP("pthread_mutex_unlock", rcr_pthread_mutex_unlock),
    IMP("pthread_self", rcr_pthread_self),
    IMP("pthread_setschedparam", rcr_pthread_setschedparam),
    IMP("pthread_setspecific", rcr_pthread_setspecific),
    IMP("sched_get_priority_max", sched_get_priority_max),
    IMP("sched_get_priority_min", sched_get_priority_min),
    IMP("sem_destroy", rcr_b_sem_destroy),
    IMP("sem_getvalue", rcr_b_sem_getvalue),
    IMP("sem_init", rcr_b_sem_init),
    IMP("sem_post", rcr_b_sem_post),
    IMP("sem_trywait", rcr_b_sem_trywait),
    IMP("sem_wait", rcr_b_sem_wait),

    /* ── GLES2: float-by-value entry points (soft-float bridges) ────────── */
    IMP("glClearColor", rcr_gl_clear_color),
    IMP("glColor4f", rcr_gl_color4f),
    IMP("glOrthof", rcr_gl_orthof),
    IMP("glRotatef", rcr_gl_rotatef),
    IMP("glTranslatef", rcr_gl_translatef),
    IMP("glUniform4f", rcr_gl_uniform4f),

    /* ── GLES2: framebuffer redirect to the offscreen present target ────── */
    IMP("glBindFramebuffer", rcr_gl_bind_framebuffer),
    IMP("glBindFramebufferOES", rcr_gl_bind_framebuffer_oes),

    /* ── GLES2: int/pointer entry points, bound straight to the device
     * driver (libGLESv2.so.2 -> libMali.so exports the full ES1+ES2 set,
     * verified 2026-12-20 against the A30 rootfs) ───────────────────────── */
    IMP("glActiveTexture", glActiveTexture),
    IMP("glAttachShader", glAttachShader),
    IMP("glBindAttribLocation", glBindAttribLocation),
    IMP("glBindBuffer", glBindBuffer),
    IMP("glBindTexture", glBindTexture),
    IMP("glBlendFunc", glBlendFunc),
    IMP("glBlendFuncSeparate", glBlendFuncSeparate),
    /* libMali exports the core name only; the OES alias has identical
     * semantics, so bind it to the core entry point. */
    IMP("glBlendFuncSeparateOES", glBlendFuncSeparate),
    IMP("glBufferData", glBufferData),
    IMP("glBufferSubData", glBufferSubData),
    IMP("glCheckFramebufferStatus", glCheckFramebufferStatus),
    IMP("glCheckFramebufferStatusOES", glCheckFramebufferStatusOES),
    IMP("glClear", glClear),
    IMP("glCompileShader", glCompileShader),
    IMP("glCreateProgram", glCreateProgram),
    IMP("glCreateShader", glCreateShader),
    IMP("glDeleteFramebuffers", glDeleteFramebuffers),
    IMP("glDeleteFramebuffersOES", glDeleteFramebuffersOES),
    IMP("glDeleteProgram", glDeleteProgram),
    IMP("glDeleteShader", glDeleteShader),
    IMP("glDeleteTextures", glDeleteTextures),
    IMP("glDisable", glDisable),
    IMP("glDisableClientState", glDisableClientState),
    IMP("glDisableVertexAttribArray", glDisableVertexAttribArray),
    IMP("glDrawArrays", glDrawArrays),
    IMP("glDrawTexfOES", glDrawTexfOES),
    IMP("glEnable", glEnable),
    IMP("glEnableClientState", glEnableClientState),
    IMP("glEnableVertexAttribArray", glEnableVertexAttribArray),
    IMP("glFinish", glFinish),
    IMP("glFramebufferTexture2D", glFramebufferTexture2D),
    IMP("glFramebufferTexture2DOES", glFramebufferTexture2DOES),
    IMP("glGenBuffers", glGenBuffers),
    IMP("glGenFramebuffers", glGenFramebuffers),
    IMP("glGenFramebuffersOES", glGenFramebuffersOES),
    IMP("glGenTextures", glGenTextures),
    IMP("glGetAttribLocation", glGetAttribLocation),
    IMP("glGetBooleanv", glGetBooleanv),
    IMP("glGetError", glGetError),
    IMP("glGetIntegerv", glGetIntegerv),
    IMP("glGetProgramInfoLog", glGetProgramInfoLog),
    IMP("glGetProgramiv", glGetProgramiv),
    IMP("glGetShaderInfoLog", glGetShaderInfoLog),
    IMP("glGetShaderiv", glGetShaderiv),
    IMP("glGetString", glGetString),
    IMP("glGetUniformLocation", glGetUniformLocation),
    IMP("glLinkProgram", glLinkProgram),
    IMP("glLoadIdentity", glLoadIdentity),
    IMP("glMatrixMode", glMatrixMode),
    IMP("glPixelStorei", glPixelStorei),
    IMP("glPopMatrix", glPopMatrix),
    IMP("glPushMatrix", glPushMatrix),
    IMP("glReadPixels", glReadPixels),
    IMP("glScissor", glScissor),
    IMP("glShaderBinary", glShaderBinary),
    IMP("glShaderSource", glShaderSource),
    IMP("glTexCoordPointer", glTexCoordPointer),
    IMP("glTexEnvf", glTexEnvf),
    IMP("glTexImage2D", glTexImage2D),
    IMP("glTexParameteri", glTexParameteri),
    IMP("glTexParameteriv", glTexParameteriv),
    IMP("glTexSubImage2D", glTexSubImage2D),
    IMP("glUniform1i", glUniform1i),
    IMP("glUniformMatrix4fv", glUniformMatrix4fv),
    IMP("glUseProgram", glUseProgram),
    IMP("glVertexAttribPointer", glVertexAttribPointer),
    IMP("glVertexPointer", glVertexPointer),
    IMP("glViewport", glViewport),
};

const int a30_imports_count =
    (int)(sizeof(a30_imports) / sizeof(a30_imports[0]));