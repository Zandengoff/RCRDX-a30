/* bionic_a30.c -- the bionic (Android armeabi-v7a) libc surface the game sees.
 *
 * The host is 32-bit ARM glibc, the engine is Android bionic.  This file owns
 * the boundaries where the two differ:
 *   - Android paths (/data/data/<pkg>/..., /sdcard/...) -> <g_data_path>/...
 *   - struct stat (104 bytes) and struct dirent (280 bytes) layouts
 *   - bionic's 4-byte pthread objects (a heap glibc object behind each slot)
 *   - bionic __sF[]/stderr and the stdio family
 *   - the engine's fixed /dev/zero arena at 0x20000000
 *   - the C++/bionic odds and ends (__cxa_guard, operator new, stack guard...)
 *
 * No float or double crosses any of these functions, so they keep the
 * default (hard-float) calling convention, which is identical for integer and
 * pointer arguments.  MIT.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "a30.h"
#include "bionic_a30.h"
#include "dcr_path.h"

/* Declared by glibc's <cxxabi.h>, which is a C++ header; the ABI function
 * itself is a plain C symbol. */
extern int __cxa_atexit(void (*fn)(void *), void *arg, void *dso);

/* Largest translated path we build; g_data_path is 512 bytes. */
#define RCR_PATH_MAX 1024

/* ======================= bionic stdio stream table ======================= */

/* bionic's __sF[] and stderr live here.  sF[0..2] are stdin/stdout/stderr. */
char rcr_sf_fake[3 * RCR_BIONIC_FILE_SIZE];
FILE *rcr_stderr_fake;

static int stream_is_fake(const FILE *f) {
  uintptr_t off = (uintptr_t)f - (uintptr_t)rcr_sf_fake;
  return off < sizeof(rcr_sf_fake);
}

/* A FILE* the engine passes may point inside the fake __sF[] array; map it to
 * the real host stream.  NULL is passed through: fflush(NULL) means "all". */
static FILE *stream_real(FILE *f) {
  if (f && stream_is_fake(f)) {
    uintptr_t off = (uintptr_t)f - (uintptr_t)rcr_sf_fake;
    switch (off / RCR_BIONIC_FILE_SIZE) {
    case 0:
      return stdin;
    case 1:
      return stdout;
    case 2:
      return stderr;
    default:
      break;
    }
  }
  return f;
}

/* ============================ path translation ============================ */

const char *rcr_data_base(void) { return RCR_ANDROID_FILES "/"; }

const char *dcr_game_root(void) { return g_data_path; }

/* `p` begins with `pre` followed by a separator or end -> the tail without
 * that separator; NULL otherwise.  "files" must not match "files2". */
static const char *after_prefix(const char *p, const char *pre) {
  size_t n = strlen(pre);
  if (strncmp(p, pre, n) != 0)
    return NULL;
  const char *t = p + n;
  if (*t == 0)
    return t;
  if (*t == '/')
    return t + 1;
  return NULL;
}

/* <g_data_path>[/sub][/tail], collapsing a trailing slash on the root. */
static void join_root(char *out, size_t cap, const char *sub, const char *tail) {
  size_t gl = strlen(g_data_path);
  size_t o;
  while (gl > 1 && g_data_path[gl - 1] == '/')
    gl--;
  o = (size_t)snprintf(out, cap, "%.*s", (int)gl, g_data_path);
  if (o < cap && sub && *sub)
    o += (size_t)snprintf(out + o, cap - o, "/%s", sub);
  if (o < cap && tail && *tail) {
    size_t tl = strlen(tail);
    while (tl && tail[tl - 1] == '/')
      tl--;
    if (tl)
      o += (size_t)snprintf(out + o, cap - o, "/%.*s", (int)tl, tail);
  }
}

/* The shared-storage roots the engine might use, longest first. */
static const char *const k_shared[] = {
    "/storage/emulated/0", "/storage/emulated/legacy", "/storage/sdcard0",
    "/sdcard",             "/mnt/sdcard",              "/mnt/extSdCard",
    NULL,
};

const char *rcr_translate_path(const char *path, char *out, size_t cap) {
  if (!path || !path[0] || !out || cap == 0)
    return path;

  /* Relative paths and the kernel's synthetic filesystems are left alone. */
  if (path[0] != '/')
    return path;
  if (!strncmp(path, "/dev/", 5) || !strncmp(path, "/proc/", 6) ||
      !strncmp(path, "/sys/", 5) || !strcmp(path, "/dev") || !strcmp(path, "/proc") ||
      !strcmp(path, "/sys"))
    return path;
  if (!g_data_path[0])
    return path;

  const char *t;

  /* The app's internal files directory -- what getBasePath() hands the engine.
   * On a phone the APK's assets are copied here before the first run; on the
   * A30 the extracted APK assets live in <gamedir>/assets/, so a name that is
   * not yet in data/files but exists in assets resolves there (gamedata_ios.bfp,
   * audio_*.bap, ...). Anything new (saves, settings) lands in data/files. */
  if ((t = after_prefix(path, RCR_ANDROID_FILES))) {
    char alt[RCR_PATH_MAX];
    join_root(alt, sizeof alt, "assets", t);
    if (access(alt, R_OK) == 0) {
      snprintf(out, cap, "%s", alt);
      return out;
    }
    join_root(out, cap, "data/files", t);
    return out;
  }
  /* The rest of internal storage: /data/data/<pkg>/cache, shared_prefs, ... */
  if ((t = after_prefix(path, RCR_ANDROID_PKG))) {
    join_root(out, cap, "data", t);
    return out;
  }
  /* External/shared storage: strip the root, keep the rest under the game dir. */
  for (int i = 0; k_shared[i]; i++) {
    if ((t = after_prefix(path, k_shared[i]))) {
      join_root(out, cap, "", t);
      return out;
    }
  }

  return path;
}

/* The inverse, for getcwd(): a host path under the game folder is reported the
 * way Android would have named it.  Returns 1 if it translated. */
static int translate_back(const char *host, char *out, size_t cap) {
  size_t gl = strlen(g_data_path);
  const char *tail, *t;
  while (gl > 1 && g_data_path[gl - 1] == '/')
    gl--;
  if (!gl || strncmp(host, g_data_path, gl) != 0)
    return 0;
  if (host[gl] != '/' && host[gl] != 0)
    return 0; /* g_data_path is a prefix of a longer name, not a parent */
  tail = host + gl;
  if ((t = after_prefix(tail, "/data/files")))
    snprintf(out, cap, RCR_ANDROID_FILES "%s%s", *t ? "/" : "", t);
  else if ((t = after_prefix(tail, "/data")))
    snprintf(out, cap, RCR_ANDROID_PKG "%s%s", *t ? "/" : "", t);
  else
    snprintf(out, cap, "/sdcard%s", tail);
  return 1;
}

/* The one place a path is translated for an actual syscall. */
static const char *host_path(const char *path, char *buf, size_t cap) {
  return rcr_translate_path(path, buf, cap);
}

/* ================================= stat =================================== */

int rcr_bionic_stat(const char *path, void *out) {
  struct stat64 st;
  char buf[RCR_PATH_MAX];
  rcr_b_stat b;
  const char *real;
  int64_t size;

  if (!path || !out) {
    errno = EFAULT;
    return -1;
  }
  real = host_path(path, buf, sizeof buf);
  /* stat64: bionic's st_size is 64-bit, and a 32-bit host stat would fail
   * with EOVERFLOW on files bigger than 2 GB. */
  if (stat64(real, &st) != 0)
    return -1;

  memset(&b, 0, sizeof b);
  size = (int64_t)st.st_size;
  b.st_dev = (uint64_t)st.st_dev;
  b.__st_ino = (uint32_t)st.st_ino;
  b.st_ino = (uint64_t)st.st_ino;
  b.st_mode = (uint32_t)st.st_mode;
  b.st_nlink = (uint32_t)(st.st_nlink ? st.st_nlink : 1);
  /* An Android app's files are owned by its uid; the engine never checks it,
   * but 10123 is what the rest of this runtime reports. */
  b.st_uid = 10123;
  b.st_gid = 10123;
  b.st_rdev = (uint64_t)st.st_rdev;
  b.st_size = size;
  b.st_blksize = 4096;
  b.st_blocks = (uint64_t)((size + 511) / 512);
  b.st_atim.tv_sec = (int32_t)st.st_atime;
  b.st_mtim.tv_sec = (int32_t)st.st_mtime;
  b.st_ctim.tv_sec = (int32_t)st.st_ctime;
  /* memcpy: the engine's buffer need not be 8-byte aligned. */
  memcpy(out, &b, sizeof b);
  return 0;
}

/* =============================== directories ============================== */

typedef struct {
  DIR *dir;
  rcr_b_dirent ent;
} rcr_dir;

void *rcr_bionic_opendir(const char *path) {
  char buf[RCR_PATH_MAX];
  const char *real;
  DIR *d;
  rcr_dir *w;

  if (!path) {
    errno = EFAULT;
    return NULL;
  }
  real = host_path(path, buf, sizeof buf);
  d = opendir(real);
  if (!d) {
    static int logged;
    if (logged++ < 16)
      rcr_log("[io] opendir(%s) -> %s: %s", path, real, strerror(errno));
    return NULL;
  }
  w = calloc(1, sizeof *w);
  if (!w) {
    closedir(d);
    errno = ENOMEM;
    return NULL;
  }
  w->dir = d;
  return w;
}

void *rcr_bionic_readdir(void *dir) {
  rcr_dir *w = dir;
  struct dirent64 *e;

  if (!w || !w->dir) {
    errno = EBADF;
    return NULL;
  }
  /* readdir64: 64-bit inode numbers exist on several host filesystems, and a
   * 32-bit readdir fails those directories with EOVERFLOW. */
  e = readdir64(w->dir);
  if (!e)
    return NULL;
  memset(&w->ent, 0, sizeof w->ent);
  w->ent.d_ino = e->d_ino ? (uint64_t)e->d_ino : 1;
  w->ent.d_reclen = (unsigned short)sizeof w->ent;
#ifdef _DIRENT_HAVE_D_TYPE
  w->ent.d_type = e->d_type;
#else
  w->ent.d_type = DT_UNKNOWN;
#endif
  snprintf(w->ent.d_name, sizeof w->ent.d_name, "%s", e->d_name);
  return &w->ent;
}

int rcr_bionic_closedir(void *dir) {
  rcr_dir *w = dir;
  int r;
  if (!w)
    return -1;
  r = closedir(w->dir);
  free(w);
  return r;
}

/* ============================ fd / path calls ============================= */

int rcr_bionic_open(const char *path, int flags, ...) {
  char buf[RCR_PATH_MAX];
  const char *real;
  mode_t mode = 0;

  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = (mode_t)va_arg(ap, int);
    va_end(ap);
  }
  if (!path) {
    errno = EFAULT;
    return -1;
  }
  real = host_path(path, buf, sizeof buf);
  return open(real, flags, mode);
}

int rcr_bionic_close(int fd) {
  /* Keep the host's stdio alive even if the engine closes "its" fd 0..2. */
  if (fd >= 0 && fd <= 2)
    return 0;
  return close(fd);
}

int rcr_bionic_mkdir(const char *path, unsigned mode) {
  char buf[RCR_PATH_MAX];
  const char *real;

  if (!path) {
    errno = EFAULT;
    return -1;
  }
  real = host_path(path, buf, sizeof buf);
  return mkdir(real, mode ? (mode_t)mode : 0777);
}

int rcr_bionic_remove(const char *path) {
  char buf[RCR_PATH_MAX];
  const char *real;

  if (!path) {
    errno = EFAULT;
    return -1;
  }
  real = host_path(path, buf, sizeof buf);
  return remove(real);
}

int rcr_bionic_chdir(const char *path) {
  char buf[RCR_PATH_MAX];
  const char *real;

  if (!path) {
    errno = EFAULT;
    return -1;
  }
  real = host_path(path, buf, sizeof buf);
  return chdir(real);
}

char *rcr_bionic_getcwd(char *buf, size_t size) {
  char android[RCR_PATH_MAX];
  char *r = getcwd(buf, size);

  if (!r)
    return NULL;
  if (buf && translate_back(r, android, sizeof android)) {
    size_t n = strlen(android) + 1;
    if (n > size) {
      errno = ERANGE;
      return NULL;
    }
    memcpy(buf, android, n);
    r = buf;
  }
  return r;
}

/* ================================ stdio =================================== */

/* A 64 KiB read buffer for each engine-opened read-only FILE, freed again at
 * close.  The table is small; a file opened past it simply keeps stdio's own
 * buffer. */
#define RCR_RBUF_COUNT 64
#define RCR_RBUF_SIZE (256u * 1024u)

static struct {
  FILE *f;
  void *buf;
} g_rbufs[RCR_RBUF_COUNT];
static pthread_mutex_t g_rbuf_lock = PTHREAD_MUTEX_INITIALIZER;

static int rbuf_track(FILE *f) {
  int slot = -1;
  pthread_mutex_lock(&g_rbuf_lock);
  for (int i = 0; i < RCR_RBUF_COUNT; i++)
    if (!g_rbufs[i].f) {
      slot = i;
      g_rbufs[i].f = f;
      break;
    }
  pthread_mutex_unlock(&g_rbuf_lock);
  return slot;
}

static void rbuf_set(int slot, void *buf) {
  pthread_mutex_lock(&g_rbuf_lock);
  g_rbufs[slot].buf = buf;
  pthread_mutex_unlock(&g_rbuf_lock);
}

static void *rbuf_untrack(FILE *f) {
  void *buf = NULL;
  pthread_mutex_lock(&g_rbuf_lock);
  for (int i = 0; i < RCR_RBUF_COUNT; i++)
    if (g_rbufs[i].f == f) {
      buf = g_rbufs[i].buf;
      g_rbufs[i].f = NULL;
      g_rbufs[i].buf = NULL;
      break;
    }
  pthread_mutex_unlock(&g_rbuf_lock);
  return buf;
}

FILE *rcr_bionic_fopen(const char *path, const char *mode) {
  char buf[RCR_PATH_MAX];
  const char *real;
  FILE *f;
  int rdonly;

  if (!path || !mode) {
    errno = EINVAL;
    return NULL;
  }
  real = host_path(path, buf, sizeof buf);
  f = fopen(real, mode);
  if (f && mode[0] == 'r' && !strchr(mode, '+')) {
#ifdef POSIX_FADV_SEQUENTIAL
    (void)posix_fadvise(fileno(f), 0, 0, POSIX_FADV_SEQUENTIAL);
#endif
  }
  if (!f) {
    static int logged;
    if (logged++ < 16)
      rcr_log("[io] fopen(%s) -> %s: %s", path, real, strerror(errno));
    return NULL;
  }
  if (g_memlog) {
    static int nful = 0;
    if (nful++ < 60)
      rcr_log("[io] fopen(%s) mode=%s real=%s", path, mode, real);
  }
  rdonly = mode[0] == 'r' && !strchr(mode, '+');
  if (rdonly) {
    int slot = rbuf_track(f);
    if (slot >= 0) {
      void *mem = malloc(RCR_RBUF_SIZE);
      if (mem) {
        if (setvbuf(f, (char *)mem, _IOFBF, RCR_RBUF_SIZE) == 0) {
          rbuf_set(slot, mem);
        } else {
          free(mem);
          rbuf_untrack(f);
        }
      } else {
        rbuf_untrack(f);
      }
    }
  }
  return f;
}

int rcr_bionic_fflush(FILE *f) { return fflush(stream_real(f)); }

int rcr_bionic_fclose(FILE *f) {
  FILE *s = stream_real(f);
  void *mem;
  int r;

  if (!s) {
    errno = EINVAL;
    return -1;
  }
  mem = rbuf_untrack(f);
  /* Closing the fake stdio would detach the host's own output; flush it. */
  if (f && stream_is_fake(f)) {
    r = fflush(s);
    free(mem);
    return r;
  }
  r = fclose(s);
  free(mem);
  return r;
}

size_t rcr_bionic_fread(void *p, size_t size, size_t n, FILE *f) {
  return fread(p, size, n, stream_real(f));
}

size_t rcr_bionic_fwrite(const void *p, size_t size, size_t n, FILE *f) {
  FILE *s = stream_real(f);

  if (!p || size == 0 || n == 0)
    return 0;
  /* The engine occasionally hands over an unaligned buffer; glibc's NEON
   * fwrite path can fault on those, so copy it first. */
  if ((uintptr_t)p & 7) {
    size_t total;
    void *tmp;
    size_t r;
    if (n > (size_t)-1 / size)
      return 0;
    total = size * n;
    tmp = malloc(total ? total : 1);
    if (!tmp)
      return 0;
    memcpy(tmp, p, total);
    r = fwrite(tmp, size, n, s);
    free(tmp);
    return r;
  }
  return fwrite(p, size, n, s);
}

int rcr_bionic_fseek(FILE *f, long off, int whence) {
  return fseek(stream_real(f), off, whence);
}

long rcr_bionic_ftell(FILE *f) { return ftell(stream_real(f)); }

int rcr_bionic_fputc(int c, FILE *f) { return fputc(c, stream_real(f)); }

int rcr_bionic_fputs(const char *s, FILE *f) { return fputs(s, stream_real(f)); }

int rcr_bionic_fprintf(FILE *f, const char *fmt, ...) {
  va_list ap;
  int r;
  va_start(ap, fmt);
  r = vfprintf(stream_real(f), fmt, ap);
  va_end(ap);
  return r;
}

int rcr_bionic_puts(const char *s) { return puts(s); }

/* ================================ memory ================================== */

int g_memlog;

/* A small allocation trace ring, dumped on a fatal signal (main.c). */
#define MEMTRACE_N 4096
typedef struct {
  uintptr_t caller;
  void *ptr;
  uint32_t size;
  char op; /* 'M' alloc, 'R' realloc, 'F' free */
} MemEvent;
static MemEvent g_memtrace[MEMTRACE_N];
static volatile unsigned g_memtrace_at;

static void memtrace_add(char op, void *ptr, size_t n, uintptr_t caller) {
  unsigned i = g_memtrace_at;
  MemEvent *e = &g_memtrace[i & (MEMTRACE_N - 1)];
  e->caller = caller;
  e->ptr = ptr;
  e->size = (uint32_t)n;
  e->op = op;
  __sync_synchronize();
  g_memtrace_at = i + 1;
}

void rcr_memtrace_dump(void) {
  unsigned at = g_memtrace_at;
  unsigned start = at > MEMTRACE_N ? at - MEMTRACE_N : 0;
  uintptr_t lb = g_mod.load_bias;
  rcr_log("[memtrace] %u events, last %u:", at, at - start);
  for (unsigned i = start; i < at; i++) {
    const MemEvent *e = &g_memtrace[i & (MEMTRACE_N - 1)];
    if (e->caller >= lb && e->caller < lb + 0x300000)
      rcr_log("[memtrace] %c %p %lu lib+0x%lx", e->op, e->ptr,
              (unsigned long)e->size, (unsigned long)(e->caller - lb));
    else
      rcr_log("[memtrace] %c %p %lu host+0x%lx", e->op, e->ptr,
              (unsigned long)e->size, (unsigned long)e->caller);
  }
}

void *rcr_bionic_malloc(size_t n) {
  uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  if (g_memlog && n >= 4096)
    rcr_log("[mem] req(%lu) from lib+0x%lx", (unsigned long)n,
            (unsigned long)(caller - (g_mod.load_bias ? g_mod.load_bias : 0)));
  void *p = malloc(n);
  memtrace_add('M', p, n, caller);
  if (g_memlog && n >= 65536)
    rcr_log("[mem] malloc(%lu) -> %p from lib+0x%lx", (unsigned long)n, p,
            (unsigned long)(caller - (g_mod.load_bias ? g_mod.load_bias : 0)));
  return p;
}

void rcr_bionic_free(void *p) {
  memtrace_add('F', p, 0, (uintptr_t)__builtin_return_address(0));
  free(p);
}

void *rcr_bionic_realloc(void *p, size_t n) {
  uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  void *q = realloc(p, n);
  memtrace_add('R', q, n, caller);
  return q;
}

void *rcr_bionic_calloc(size_t n, size_t s) {
  uintptr_t caller = (uintptr_t)__builtin_return_address(0);
  void *q = calloc(n, s);
  memtrace_add('C', q, n * s, caller);
  return q;
}

void *rcr_bionic_mmap(void *addr, size_t len, int prot, int flags, int fd, long off) {
  /* No fixed-address arena in this engine (verified against the 5play v7a
   * build: nothing maps /dev/zero at a fixed address), so the JSR port's
   * 0x20000000 dance is gone; plain mmap semantics. */
  return mmap(addr, len, prot, flags, fd, (off_t)off);
}

int rcr_bionic_munmap(void *addr, size_t len) { return munmap(addr, len); }

/* ============================== pthread ABI =============================== */

/* bionic's pthread_mutex_t is one 32-bit word; we store a heap glibc mutex
 * there.  A zero word is lazily initialised on first lock, as is bionic's
 * static-initialiser encoding (0x4000 recursive, 0x8000 error-check). */
static pthread_mutex_t g_mutex_create_lock = PTHREAD_MUTEX_INITIALIZER;

static int is_bionic_mutex_word(uintptr_t v) { return v < 0x10000u; }

static pthread_mutex_t *mutex_slot(void **m) {
  uintptr_t v;
  pthread_mutex_t *real;

  if (!m)
    return NULL;
  v = (uintptr_t)*m;
  if (!is_bionic_mutex_word(v))
    return (pthread_mutex_t *)v;

  pthread_mutex_lock(&g_mutex_create_lock);
  v = (uintptr_t)*m;
  if (!is_bionic_mutex_word(v)) {
    pthread_mutex_unlock(&g_mutex_create_lock);
    return (pthread_mutex_t *)v;
  }
  real = calloc(1, sizeof *real);
  if (real) {
    if (v == 0x4000) {
      pthread_mutexattr_t a;
      pthread_mutexattr_init(&a);
      pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
      pthread_mutex_init(real, &a);
      pthread_mutexattr_destroy(&a);
    } else if (v == 0x8000) {
      pthread_mutexattr_t a;
      pthread_mutexattr_init(&a);
      pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK);
      pthread_mutex_init(real, &a);
      pthread_mutexattr_destroy(&a);
    } else {
      pthread_mutex_init(real, NULL);
    }
    *m = real;
  }
  pthread_mutex_unlock(&g_mutex_create_lock);
  return real;
}

int rcr_pthread_mutex_init(void **m, const void *attr) {
  pthread_mutex_t *real;
  int type = 0;

  if (!m)
    return EINVAL;
  (void)attr;
  if (attr)
    type = (int)(*(const uint32_t *)attr);
  /* Re-initialising an already-initialised mutex is undefined in bionic too;
   * replace the old object rather than leak it. */
  if (!is_bionic_mutex_word((uintptr_t)*m)) {
    pthread_mutex_destroy((pthread_mutex_t *)*m);
    free(*m);
    *m = NULL;
  }
  real = calloc(1, sizeof *real);
  if (!real)
    return ENOMEM;
  if (type == 1) { /* bionic PTHREAD_MUTEX_RECURSIVE */
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(real, &a);
    pthread_mutexattr_destroy(&a);
  } else {
    pthread_mutex_init(real, NULL);
  }
  *m = real;
  return 0;
}

int rcr_pthread_mutex_destroy(void **m) {
  uintptr_t v;

  if (!m)
    return 0;
  v = (uintptr_t)*m;
  if (!is_bionic_mutex_word(v)) {
    pthread_mutex_destroy((pthread_mutex_t *)v);
    free((void *)v);
  }
  *m = NULL;
  return 0;
}

int rcr_pthread_mutex_lock(void **m) {
  pthread_mutex_t *real = mutex_slot(m);
  if (!real)
    return EINVAL;
  return pthread_mutex_lock(real);
}

int rcr_pthread_mutex_unlock(void **m) {
  uintptr_t v;

  if (!m)
    return EINVAL;
  v = (uintptr_t)*m;
  if (is_bionic_mutex_word(v))
    return 0; /* not locked: nothing to release */
  return pthread_mutex_unlock((pthread_mutex_t *)v);
}

/* pthread_attr_t record (see the attr section at the end of this file). */
typedef struct {
  pthread_attr_t real;
  int stacksize_set;
  int detach_set;
} rcr_attr_rec;
/* Registry of live attr records (defined in the attr section below). */
#define RCR_ATTR_MAX 64
static rcr_attr_rec *g_attr_recs[RCR_ATTR_MAX];
static rcr_attr_rec *attr_rec_of(void *v);

typedef struct {
  void *(*fn)(void *);
  void *arg;
} rcr_thread_start;

static void *rcr_thread_entry(void *p) {
  rcr_thread_start t = *(rcr_thread_start *)p;
  free(p);
  return t.fn(t.arg);
}

int rcr_pthread_create(unsigned *tid, const void *attr, void *(*fn)(void *), void *arg) {
  rcr_thread_start *t;
  pthread_attr_t a;
  pthread_t pt;
  int r;

  (void)attr;
  if (tid)
    *tid = 0;
  /* The engine's thread helper returns success when it has no start routine. */
  if (!fn)
    return 0;

  t = malloc(sizeof *t);
  if (!t)
    return ENOMEM;
  t->fn = fn;
  t->arg = arg;

  pthread_attr_init(&a);
  /* An rcr_pthread_attr_init() record (a heap pointer in the engine's word)
   * already carries the engine's stack size / detach state in its glibc
   * attr; the JSR-era engines without attr records encoded detach in bit 0
   * of the word. */
  rcr_attr_rec *rec = attr_rec_of((void *)attr);
  if (rec) {
    r = pthread_create(&pt, &rec->real, rcr_thread_entry, t);
    pthread_attr_destroy(&a);
  } else {
    pthread_attr_setstacksize(&a, 1024u * 1024u);
    if (attr && ((*(const uint32_t *)attr) & 1u))
      pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    r = pthread_create(&pt, &a, rcr_thread_entry, t);
    pthread_attr_destroy(&a);
  }
  if (r != 0) {
    free(t);
    return r;
  }
  if (tid)
    *tid = (unsigned)(uintptr_t)pt;
  return 0;
}

void rcr_pthread_exit(void *ret) {
  pthread_exit(ret);
  __builtin_unreachable();
}

/* bionic and glibc agree that pthread_key_t is one 32-bit word. */
_Static_assert(sizeof(pthread_key_t) == sizeof(unsigned), "pthread_key_t is 32 bits");

int rcr_pthread_key_create(unsigned *key, void (*dtor)(void *)) {
  if (!key)
    return EINVAL;
  return pthread_key_create((pthread_key_t *)key, dtor);
}

int rcr_pthread_key_delete(unsigned key) { return pthread_key_delete((pthread_key_t)key); }

void *rcr_pthread_getspecific(unsigned key) {
  return pthread_getspecific((pthread_key_t)key);
}

int rcr_pthread_setspecific(unsigned key, const void *v) {
  return pthread_setspecific((pthread_key_t)key, v);
}

/* ============================ C++/bionic odds ============================= */

/* libc++'s guard object: byte 0 is "initialised". */
int rcr_cxa_guard_acquire(long *g) {
  unsigned char expected = 0;
  if (!g)
    return 0;
  return __atomic_compare_exchange_n((unsigned char *)g, &expected, 1, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void rcr_cxa_guard_release(long *g) {
  if (g)
    __atomic_store_n((unsigned char *)g, 1, __ATOMIC_RELEASE);
}

void rcr_cxa_guard_abort(long *g) {
  if (g)
    __atomic_store_n((unsigned char *)g, 0, __ATOMIC_RELEASE);
}

void rcr_cxa_pure_virtual(void) {
  rcr_log("[cxx] pure virtual function called");
  abort();
}

void *rcr_operator_new(unsigned size) { return malloc(size ? size : 1); }

void *rcr_operator_new_array(unsigned size) { return malloc(size ? size : 1); }

void rcr_operator_delete(void *p) { free(p); }

void rcr_operator_delete_array(void *p) { free(p); }

int rcr_stack_chk_guard = 0x42424242;

void rcr_stack_chk_fail(void) {
  rcr_log("[cxx] __stack_chk_fail: stack canary corrupted");
  abort();
}

/* The engine is mapped by hand (so_load), never through dlopen, so it never
 * joins the dynamic linker's link_map.  It imports __gnu_Unwind_Find_exidx as
 * a WEAK UNDEFINED symbol (we bind it here), and the unwinder needs it to find
 * the engine's .ARM.exidx while propagating a C++ exception.  Without a real
 * implementation the lookup returns NULL and the unwinder aborts ("exidx not
 * found").  Hand it the table directly: the engine binary-searches 8-byte
 * entries from the returned base, with *count = number of entries. */
static uintptr_t g_exidx_base;
static unsigned g_exidx_count;
static int g_exidx_ready;

static void rcr_exidx_init(void) {
  g_exidx_ready = 1;
  g_exidx_base = 0;
  g_exidx_count = 0;
  if (!g_mod.shdr || !g_mod.ehdr) {
    rcr_log("[unwind] no section headers; exidx unavailable");
    return;
  }
  int n = g_mod.ehdr->e_shnum;
  for (int i = 0; i < n; i++) {
    /* SHT_ARM_EXIDX == 7 */
    if (g_mod.shdr[i].sh_type == 7) {
      g_exidx_base = g_mod.load_bias + g_mod.shdr[i].sh_addr;
      g_exidx_count = (unsigned)(g_mod.shdr[i].sh_size / 8);
      rcr_log("[unwind] engine .ARM.exidx #%d at %p, %u entries (size %u)",
              i, (void *)g_exidx_base, g_exidx_count,
              (unsigned)g_mod.shdr[i].sh_size);
      break;
    }
  }
  if (!g_exidx_base)
    rcr_log("[unwind] no SHT_ARM_EXIDX section found in engine");
}

void *rcr_unwind_find_exidx(void *pc, int *count) {
  uintptr_t p = (uintptr_t)pc;
  uintptr_t lb = g_mod.load_bias;
  static int logged;
  if (!g_exidx_ready)
    rcr_exidx_init();
  if (logged++ < 24)
    rcr_log("[unwind] Find_exidx pc=%p (lib+0x%lx) -> base %p count %u",
            (void *)p, (unsigned long)(p - lb), (void *)g_exidx_base,
            g_exidx_count);
  /* Only addresses inside the engine image unwind through this table. */
  if (g_exidx_base && p >= (uintptr_t)g_mod.load_virtbase &&
      p < (uintptr_t)g_mod.load_virtbase + g_mod.load_size) {
    if (count)
      *count = (int)g_exidx_count;
    return (void *)g_exidx_base;
  }
  if (count)
    *count = 0;
  return NULL;
}

int rcr_aeabi_atexit(void (*fn)(void *), void *arg, void *dso) {
  return __cxa_atexit(fn, arg, dso);
}

int rcr_android_log_print(int prio, const char *tag, const char *fmt, ...) {
  static const char level[] = {'?', '?', 'V', 'D', 'I', 'W', 'E', 'F', 'S'};
  char lv = (prio >= 0 && prio <= 8) ? level[prio] : '?';
  va_list ap;

  va_start(ap, fmt);
  fprintf(stderr, "[%c/%s] ", lv, tag ? tag : "-");
  vfprintf(stderr, fmt ? fmt : "(null)", ap);
  fputc('\n', stderr);
  fflush(stderr);
  va_end(ap);
  return 1;
}

int rcr_bionic_abort(void) {
  rcr_log("[abort] the engine called abort()");
  abort();
  __builtin_unreachable();
}

int rcr_bionic_raise(int sig) {
  static int logged;
  if (logged++ < 8)
    rcr_log("[signal] the engine raised signal %d", sig);
  return raise(sig);
}

/* =========================== string / bytes =============================== */

void *rcr_bionic_memset(void *d, int c, size_t n) { return memset(d, c, n); }

void *rcr_bionic_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }

void *rcr_bionic_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }

int rcr_bionic_memcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

void *rcr_bionic_memchr(const void *p, int c, size_t n) { return memchr(p, c, n); }

char *rcr_bionic_strcat(char *d, const char *s) { return strcat(d, s); }

char *rcr_bionic_strchr(const char *s, int c) { return strchr(s, c); }

int rcr_bionic_strcmp(const char *a, const char *b) { return strcmp(a, b); }

char *rcr_bionic_strcpy(char *d, const char *s) { return strcpy(d, s); }

size_t rcr_bionic_strlen(const char *s) { return strlen(s); }

int rcr_bionic_strncmp(const char *a, const char *b, size_t n) { return strncmp(a, b, n); }

char *rcr_bionic_strrchr(const char *s, int c) { return strrchr(s, c); }

int rcr_bionic_strcasecmp(const char *a, const char *b) { return strcasecmp(a, b); }

char *rcr_bionic_strerror(int err) { return strerror(err); }

int rcr_bionic_toupper(int c) {
  if (c == EOF)
    return EOF;
  return toupper((unsigned char)c);
}

/* ================================ time ==================================== */

int rcr_bionic_clock_gettime(int clk, void *ts) {
  struct timespec t;
  rcr_b_timespec *b = ts;

  if (!b) {
    errno = EINVAL;
    return -1;
  }
  /* bionic's 32-bit clock ids are the Linux ARM ids on glibc too. */
  if (clock_gettime((clockid_t)clk, &t) != 0)
    return -1;
  b->tv_sec = (int32_t)t.tv_sec;
  b->tv_nsec = (int32_t)t.tv_nsec;
  return 0;
}

long rcr_bionic_time(long *t) {
  time_t now = time(NULL);
  if (t)
    *t = (long)now;
  return (long)now;
}

void *rcr_bionic_gmtime(const long *t) {
  /* glibc's struct tm (9 ints, tm_gmtoff, tm_zone) is bionic's 44-byte shape. */
  _Static_assert(sizeof(struct tm) == 44, "struct tm layout matches bionic");
  time_t v = t ? (time_t)*t : time(NULL);
  return gmtime(&v);
}

void *rcr_bionic_localtime(const long *t) {
  time_t v = t ? (time_t)*t : time(NULL);
  return localtime(&v);
}

unsigned rcr_bionic_sleep(unsigned seconds) { return (unsigned)sleep(seconds); }

long rcr_bionic_lrand48(void) { return lrand48(); }

void rcr_bionic_srand48(long seed) { srand48(seed); }

void rcr_bionic_qsort(void *base, size_t n, size_t size,
                      int (*cmp)(const void *, const void *)) {
  qsort(base, n, size, cmp);
}

/* ================================ init ==================================== */

void rcr_bionic_init(void) {
  rcr_stderr_fake = stderr;
  rcr_bionic_ctype_init();
  /* <gamedir>/data/files is the engine's internal files directory (what
   * getFilesDir() names on Android): saves and any new files go here. The
   * extracted APK assets are read from <gamedir>/assets/ via the fallback
   * in rcr_translate_path. */
  if (g_data_path[0]) {
    char d[600];
    snprintf(d, sizeof d, "%s/data", g_data_path);
    mkdir(d, 0777);
    snprintf(d, sizeof d, "%s/data/files", g_data_path);
    mkdir(d, 0777);
  }
  rcr_log("[bionic] init: data path %s; stream shims + ctype tables installed",
          g_data_path[0] ? g_data_path : "(unset)");
}
/* ===================== RCR additions (2026-12-20) ========================= */

char *rcr_bionic_fgets(char *s, int size, FILE *f) {
  return fgets(s, size, stream_real(f));
}

/* bionic's strlcpy/strlcat (glibc < 2.38 has neither). BSD semantics. */
size_t rcr_bionic_strlcpy(char *d, const char *s, size_t cap) {
  size_t n = strlen(s);
  if (cap != 0) {
    size_t c = n < cap - 1 ? n : cap - 1;
    memcpy(d, s, c);
    d[c] = '\0';
  }
  return n;
}

size_t rcr_bionic_strlcat(char *d, const char *s, size_t cap) {
  size_t have = strlen(d);
  if (have >= cap)
    return cap + strlen(s);
  return have + rcr_bionic_strlcpy(d + have, s, cap - have);
}

/* ------------------------------ bionic ctype tables -----------------------
 * The engine was compiled against old-bionic <ctype.h>, where tolower() and
 * friends are macros indexing three exported data symbols:
 *
 *   extern const char  *_ctype_;          bits, table[1+(unsigned char)c]
 *   extern const short *_tolower_tab_;    table[1+c]
 *   extern const short *_toupper_tab_;    table[1+c]
 *
 * with _U 0x01, _L 0x02, _N 0x04, _S 0x08, _P 0x10, _C 0x20, _X 0x40,
 * _B 0x80 -- and the bionic quirk (noted in the old NDK headers) that _B is
 * set on SPACE only. C locale, ASCII: 128..255 classify as nothing.
 * The import table binds each symbol to the address of the pointer variable
 * below (the engine loads the variable, then indexes the table it points
 * at -- the same shape the android32-lineage Vita ports use). */

#define RC_BT_U 0x01
#define RC_BT_L 0x02
#define RC_BT_N 0x04
#define RC_BT_S 0x08
#define RC_BT_P 0x10
#define RC_BT_C 0x20
#define RC_BT_X 0x40
#define RC_BT_B 0x80

static char rcr_ctype_table[257];
static short rcr_tolower_table[257];
static short rcr_toupper_table[257];

const char *rcr_bionic_ctype = rcr_ctype_table;
const short *rcr_bionic_tolower_tab = rcr_tolower_table;
const short *rcr_bionic_toupper_tab = rcr_toupper_table;

void rcr_bionic_ctype_init(void) {
  for (int c = 0; c <= 256; c++) {
    int ch = c - 1; /* table[1+ch]; slot 0 is the EOF dummy */
    char bits = 0;
    short lower = (short)ch, upper = (short)ch;
    if (ch >= 0 && ch <= 255) {
      if (ch < 0x20 || ch == 0x7f)
        bits |= RC_BT_C;
      if (ch >= 'A' && ch <= 'Z') { bits |= RC_BT_U; lower = (short)(ch + 32); }
      if (ch >= 'a' && ch <= 'z') { bits |= RC_BT_L; upper = (short)(ch - 32); }
      if (ch >= '0' && ch <= '9') bits |= RC_BT_N;
      if ((ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F')) bits |= RC_BT_X;
      if (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\v' || ch == '\f' ||
          ch == '\r')
        bits |= RC_BT_S;
      if (ch == ' ')
        bits |= RC_BT_B; /* bionic quirk: _B on space only */
      if ((bits & (RC_BT_U | RC_BT_L | RC_BT_N)) == 0 && ch >= 0x20 &&
          ch < 0x7f)
        bits |= RC_BT_P;
    }
    rcr_ctype_table[c] = bits;
    rcr_tolower_table[c] = lower;
    rcr_toupper_table[c] = upper;
  }
}

/* --------------------------- pthread cond / attr / extra ------------------
 * Same slot discipline as the mutexes above: a 32-bit word in the engine's
 * storage holds a heap pointer (>= 0x10000) to the real glibc object; words
 * below that are bionic static-encoding remnants and get a lazily allocated
 * object. bionic's pthread_cond_t/sem_t/pthread_attr_t are at least 4 bytes,
 * so writing one word never overflows the engine's storage. */

static pthread_mutex_t g_slot_lock = PTHREAD_MUTEX_INITIALIZER;

#define RC_SLOT_ALLOC(word, type, init_call)                                    \
  ({                                                                            \
    type *obj = (type *)(word);                                                 \
    if ((uintptr_t)(word) < 0x10000u) {                                         \
      pthread_mutex_lock(&g_slot_lock);                                         \
      obj = (type *)(word);                                                     \
      if ((uintptr_t)obj < 0x10000u) {                                          \
        obj = calloc(1, sizeof *obj);                                           \
        if (obj) {                                                              \
          init_call;                                                            \
          *(void **)(word) = obj;                                               \
        }                                                                       \
      }                                                                         \
      pthread_mutex_unlock(&g_slot_lock);                                       \
    }                                                                           \
    obj;                                                                        \
  })

int rcr_pthread_mutexattr_init(void **a) {
  if (!a)
    return EINVAL;
  *(void **)a = NULL; /* typeless: the recorded type rides in the caller's */
  return 0;
}
int rcr_pthread_mutexattr_destroy(void **a) {
  (void)a;
  return 0;
}
int rcr_pthread_mutexattr_settype(void **a, int type) {
  if (a)
    *(uint32_t *)a = (uint32_t)type; /* read back by mutex_init */
  return 0;
}

int rcr_pthread_mutex_trylock(void **m) {
  pthread_mutex_t *real = mutex_slot(m);
  return real ? pthread_mutex_trylock(real) : EINVAL;
}

/* pthread_cond_t: same slot discipline as the mutex/sem: the 32-bit bionic
 * word holds a heap glibc pthread_cond_t*.  Keep a registry of the objects
 * we handed out; init may be called on uninitialised storage and destroy on
 * a word that was never initialised. */
#define RCR_COND_REG_MAX 128
static pthread_cond_t *g_cond_reg[RCR_COND_REG_MAX];

static int cond_registered(pthread_cond_t *p) {
  for (int i = 0; i < RCR_COND_REG_MAX; i++)
    if (g_cond_reg[i] == p)
      return 1;
  return 0;
}
static int cond_register(pthread_cond_t *p) {
  for (int i = 0; i < RCR_COND_REG_MAX; i++)
    if (!g_cond_reg[i]) {
      g_cond_reg[i] = p;
      return 1;
    }
  return 0;
}
static void cond_unregister(pthread_cond_t *p) {
  for (int i = 0; i < RCR_COND_REG_MAX; i++)
    if (g_cond_reg[i] == p) {
      g_cond_reg[i] = NULL;
      return;
    }
}

int rcr_pthread_cond_init(void **c, const void *attr) {
  uintptr_t old;
  pthread_cond_t *real;
  (void)attr;
  if (!c)
    return EINVAL;
  old = (uintptr_t)*c;
  if (old >= 0x10000u && cond_registered((pthread_cond_t *)old)) {
    pthread_mutex_lock(&g_slot_lock);
    int had = cond_registered((pthread_cond_t *)old);
    if (had)
      cond_unregister((pthread_cond_t *)old);
    pthread_mutex_unlock(&g_slot_lock);
    if (had) {
      pthread_cond_destroy((pthread_cond_t *)old);
      free((void *)old);
    }
  }
  real = calloc(1, sizeof *real);
  if (!real)
    return ENOMEM;
  if (pthread_cond_init(real, NULL) != 0) {
    free(real);
    return -1;
  }
  pthread_mutex_lock(&g_slot_lock);
  if (!cond_register(real)) {
    pthread_mutex_unlock(&g_slot_lock);
    pthread_cond_destroy(real);
    free(real);
    return ENOMEM;
  }
  pthread_mutex_unlock(&g_slot_lock);
  *(void **)c = real;
  return 0;
}

int rcr_pthread_cond_destroy(void **c) {
  uintptr_t old;
  if (!c)
    return 0;
  old = (uintptr_t)*c;
  if (old >= 0x10000u && cond_registered((pthread_cond_t *)old)) {
    pthread_mutex_lock(&g_slot_lock);
    int had = cond_registered((pthread_cond_t *)old);
    if (had)
      cond_unregister((pthread_cond_t *)old);
    pthread_mutex_unlock(&g_slot_lock);
    if (had) {
      pthread_cond_destroy((pthread_cond_t *)old);
      free((void *)old);
    }
  }
  *(void **)c = NULL;
  return 0;
}

static pthread_cond_t *cond_slot(void **c) {
  uintptr_t v;
  pthread_cond_t *real;
  if (!c)
    return NULL;
  v = (uintptr_t)*c;
  if (v >= 0x10000u && cond_registered((pthread_cond_t *)v))
    return (pthread_cond_t *)v;
  /* Zero/static bionic initialiser: create lazily. */
  pthread_mutex_lock(&g_slot_lock);
  v = (uintptr_t)*c;
  if (v >= 0x10000u && cond_registered((pthread_cond_t *)v)) {
    pthread_mutex_unlock(&g_slot_lock);
    return (pthread_cond_t *)v;
  }
  real = calloc(1, sizeof *real);
  if (real && pthread_cond_init(real, NULL) == 0 && cond_register(real)) {
    *(void **)c = real;
  } else {
    if (real)
      free(real);
    real = NULL;
  }
  pthread_mutex_unlock(&g_slot_lock);
  return real;
}

int rcr_pthread_cond_wait(void **c, void **m) {
  pthread_cond_t *real = cond_slot(c);
  pthread_mutex_t *mx = mutex_slot(m);
  return (real && mx) ? pthread_cond_wait(real, mx) : EINVAL;
}

int rcr_pthread_cond_timedwait(void **c, void **m, const void *abstime) {
  pthread_cond_t *real = cond_slot(c);
  pthread_mutex_t *mx = mutex_slot(m);
  struct timespec ts;
  const rcr_b_timespec *b = abstime;
  if (!real || !mx || !b)
    return EINVAL;
  ts.tv_sec = b->tv_sec;
  ts.tv_nsec = b->tv_nsec;
  return pthread_cond_timedwait(real, mx, &ts);
}

int rcr_pthread_cond_signal(void **c) {
  pthread_cond_t *real = cond_slot(c);
  return real ? pthread_cond_signal(real) : EINVAL;
}

int rcr_pthread_cond_broadcast(void **c) {
  pthread_cond_t *real = cond_slot(c);
  return real ? pthread_cond_broadcast(real) : EINVAL;
}

/* pthread_attr_t record type: rcr_attr_rec (declared near the thread
 * helpers above, before its first use).
 *
 * Callers pass a pthread_attr_t variable that may be UNINITIALISED stack
 * memory (SDL_SYS_CreateThread does: `pthread_attr_t attr;` then
 * pthread_attr_init(&attr)).  A bionic pthread_attr_t is 4 bytes, so the
 * "pointer >= 0x10000 means an existing record" test mistook stack garbage
 * for a live record: pthread_attr_destroy + free(garbage) corrupted the
 * heap (or made the following pthread_create fail) right at SDL_CreateThread
 * when the audio device opens.  Keep a registry of the records we handed out
 * and only treat a value as a record when it is in that registry. */
static rcr_attr_rec *attr_rec_of(void *v) {
  uintptr_t p = (uintptr_t)v;
  if (p < 0x10000u)
    return NULL;
  for (int i = 0; i < RCR_ATTR_MAX; i++)
    if ((uintptr_t)g_attr_recs[i] == p)
      return g_attr_recs[i];
  return NULL;
}

static void attr_rec_forget(rcr_attr_rec *rec) {
  for (int i = 0; i < RCR_ATTR_MAX; i++)
    if (g_attr_recs[i] == rec) {
      g_attr_recs[i] = NULL;
      return;
    }
}

int rcr_pthread_attr_init(void **a) {
  rcr_attr_rec *rec;
  if (!a)
    return EINVAL;
  {
    rcr_attr_rec *old = attr_rec_of(*a);
    if (old) {
      pthread_attr_destroy(&old->real);
      attr_rec_forget(old);
      free(old);
    } else if ((uintptr_t)*a >= 0x10000u) {
      static int warned;
      if (!warned++)
        rcr_log("[pthread] attr_init on uninitialised attr %p (ignored, not freed)",
                *a);
    }
  }
  rec = calloc(1, sizeof *rec);
  if (!rec)
    return ENOMEM;
  pthread_attr_init(&rec->real);
  {
    int slot = -1;
    for (int i = 0; i < RCR_ATTR_MAX; i++)
      if (!g_attr_recs[i]) {
        slot = i;
        break;
      }
    if (slot >= 0)
      g_attr_recs[slot] = rec;
  }
  *(void **)a = rec;
  return 0;
}

int rcr_pthread_attr_destroy(void **a) {
  rcr_attr_rec *rec;
  if (!a)
    return EINVAL;
  rec = attr_rec_of(*a);
  if (rec) {
    pthread_attr_destroy(&rec->real);
    attr_rec_forget(rec);
    free(rec);
    *(void **)a = NULL;
  }
  return 0;
}

int rcr_pthread_attr_setdetachstate(void **a, int state) {
  rcr_attr_rec *rec = a ? attr_rec_of(*a) : NULL;
  if (!rec)
    return EINVAL;
  rec->detach_set = 1;
  return pthread_attr_setdetachstate(&rec->real,
                                     state == 1 ? PTHREAD_CREATE_DETACHED
                                                : PTHREAD_CREATE_JOINABLE);
}

int rcr_pthread_attr_setstacksize(void **a, size_t size) {
  rcr_attr_rec *rec = a ? attr_rec_of(*a) : NULL;
  if (!rec)
    return EINVAL;
  rec->stacksize_set = 1;
  return pthread_attr_setstacksize(&rec->real, size);
}

unsigned rcr_pthread_self(void) { return (unsigned)(uintptr_t)pthread_self(); }

int rcr_pthread_join(unsigned tid, void **retval) {
  return pthread_join((pthread_t)(uintptr_t)tid, retval);
}

int rcr_pthread_detach(unsigned tid) {
  return pthread_detach((pthread_t)(uintptr_t)tid);
}

int rcr_pthread_getschedparam(unsigned tid, int *policy, void *param) {
  struct sched_param sp;
  int r = pthread_getschedparam((pthread_t)(uintptr_t)tid, policy, &sp);
  if (r == 0 && param)
    *(int *)param = sp.sched_priority;
  return r;
}

int rcr_pthread_setschedparam(unsigned tid, int policy, const void *param) {
  struct sched_param sp;
  static int logged;
  sp.sched_priority = param ? *(const int *)param : 0;
  int r = pthread_setschedparam((pthread_t)(uintptr_t)tid, policy, &sp);
  /* Unprivileged Android hosts refuse scheduling changes; the engine treats
   * a failure as fatal more easily than a no-op. Log once, absorb. */
  if (r != 0 && logged++ < 4)
    rcr_log("[pthread] setschedparam(%u, %d, %d) failed (%d); ignoring", tid,
            policy, sp.sched_priority, r);
  if (r != 0 && (r == EPERM || r == EINVAL))
    return 0;
  return r;
}

/* --------------------------------- sem -----------------------------------
 * bionic's sem_t is one 32-bit word; the slot holds a heap glibc sem_t. */

/* bionic's sem_t is one 32-bit word; our shim stores a heap glibc sem_t*
 * in it.  The engine's SDL allocates the word with SDL_malloc(4) and calls
 * sem_init on it; the contents are therefore uninitialised garbage.  Keep a
 * registry of the sem_t objects we handed out so destroy/slot lookups never
 * mistake (or free) a garbage word. */
#define RCR_SEM_REG_MAX 128
static sem_t *g_sem_reg[RCR_SEM_REG_MAX];

static int sem_registered(sem_t *p) {
  for (int i = 0; i < RCR_SEM_REG_MAX; i++)
    if (g_sem_reg[i] == p)
      return 1;
  return 0;
}
static int sem_register(sem_t *p) {
  for (int i = 0; i < RCR_SEM_REG_MAX; i++)
    if (!g_sem_reg[i]) {
      g_sem_reg[i] = p;
      return 1;
    }
  return 0;
}
static void sem_unregister(sem_t *p) {
  for (int i = 0; i < RCR_SEM_REG_MAX; i++)
    if (g_sem_reg[i] == p) {
      g_sem_reg[i] = NULL;
      return;
    }
}

static sem_t *sem_slot(void **s) {
  uintptr_t v;
  sem_t *real;
  if (!s)
    return NULL;
  v = (uintptr_t)*s;
  if (v >= 0x10000u && sem_registered((sem_t *)v))
    return (sem_t *)v;
  /* A zero/static word: lazily create the real semaphore (as bionic's
   * static initialiser semantics would). */
  pthread_mutex_lock(&g_slot_lock);
  v = (uintptr_t)*s;
  if (v >= 0x10000u && sem_registered((sem_t *)v)) {
    pthread_mutex_unlock(&g_slot_lock);
    return (sem_t *)v;
  }
  real = calloc(1, sizeof *real);
  if (real && sem_init(real, 0, 0) == 0 && sem_register(real)) {
    *(void **)s = real;
  } else {
    if (real)
      free(real);
    real = NULL;
  }
  pthread_mutex_unlock(&g_slot_lock);
  return real;
}

int rcr_b_sem_init(void *sem, int pshared, unsigned value) {
  sem_t *real;
  uintptr_t old;
  static int logged;
  if (!sem)
    return EINVAL;
  old = *(uintptr_t *)sem;
  if (old >= 0x10000u && sem_registered((sem_t *)old)) {
    pthread_mutex_lock(&g_slot_lock);
    if (sem_registered((sem_t *)old)) {
      sem_unregister((sem_t *)old);
      pthread_mutex_unlock(&g_slot_lock);
      sem_destroy((sem_t *)old);
      free((void *)old);
    } else {
      pthread_mutex_unlock(&g_slot_lock);
    }
  }
  if (pshared != 0 && logged++ < 4)
    rcr_log("[sem] pshared=%d requested; serving a private semaphore", pshared);
  real = calloc(1, sizeof *real);
  if (!real)
    return ENOMEM;
  if (sem_init(real, 0, value) != 0) {
    free(real);
    return -1;
  }
  pthread_mutex_lock(&g_slot_lock);
  if (!sem_register(real)) {
    pthread_mutex_unlock(&g_slot_lock);
    sem_destroy(real);
    free(real);
    return ENOMEM;
  }
  pthread_mutex_unlock(&g_slot_lock);
  *(void **)sem = real;
  return 0;
}

int rcr_b_sem_destroy(void *sem) {
  uintptr_t old;
  if (!sem)
    return EINVAL;
  old = *(uintptr_t *)sem;
  if (old >= 0x10000u && sem_registered((sem_t *)old)) {
    pthread_mutex_lock(&g_slot_lock);
    int had = sem_registered((sem_t *)old);
    if (had)
      sem_unregister((sem_t *)old);
    pthread_mutex_unlock(&g_slot_lock);
    if (had) {
      sem_destroy((sem_t *)old);
      free((void *)old);
    }
  }
  *(void **)sem = NULL;
  return 0;
}

int rcr_b_sem_wait(void *sem) {
  sem_t *real = sem_slot((void **)sem);
  return real ? sem_wait(real) : EINVAL;
}

int rcr_b_sem_trywait(void *sem) {
  sem_t *real = sem_slot((void **)sem);
  return real ? sem_trywait(real) : EINVAL;
}

int rcr_b_sem_post(void *sem) {
  sem_t *real = sem_slot((void **)sem);
  return real ? sem_post(real) : EINVAL;
}

int rcr_b_sem_getvalue(void *sem, int *value) {
  sem_t *real = sem_slot((void **)sem);
  return (real && value) ? sem_getvalue(real, value) : EINVAL;
}

/* ------------------------- C++ ABI odds and ends -------------------------- */

void *rcr_cxa_begin_cleanup(void *cleanup) {
  (void)cleanup;
  return NULL; /* legacy cleanup registration: nothing to register here */
}

void rcr_cxa_call_unexpected(void *exc) {
  rcr_log("[cxx] __cxa_call_unexpected(%p): exception escaped a noexcept", exc);
  abort();
}

int rcr_cxa_type_match(const void *exp, const void *comp, int *result) {
  (void)exp;
  (void)comp;
  if (result)
    *result = 0;
  return 0;
}

/* ----------------------- __aeabi memory helpers -------------------------- */

void *rcr_aeabi_memclr(void *d, size_t n) { return memset(d, 0, n); }
void *rcr_aeabi_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void *rcr_aeabi_memmove(void *d, const void *s, size_t n) { return memmove(d, s, n); }
/* AEABI reverses memset's 2nd/3rd args: __aeabi_memset(dest, n, c), NOT
 * (dest, c, n). Getting this backwards makes every engine fill write the
 * wrong count with the wrong byte (e.g. RegionObjs_Init's "fill 213 bytes
 * with 0xff" became memset(dest, 213, 255) -> a 42-byte heap overflow). */
void *rcr_aeabi_memset(void *d, size_t n, int c) { return memset(d, c, n); }

/* ---------------------------- ANativeWindow ------------------------------
 * Video is host-owned (rcr_bridge hooks the window creation), so the
 * engine's static SDL should never get here; if it does, hand back an
 * opaque non-NULL window so nothing dereferences NULL. */

static char rcr_fake_native_window[64];

void *rcr_anative_window_from_surface(void *env, void *surface) {
  (void)env;
  (void)surface;
  rcr_log("[native-window] fromSurface answered with a fake window");
  return rcr_fake_native_window;
}

int rcr_anative_window_set_buffers_geometry(void *win, int w, int h, int usage) {
  (void)win;
  (void)usage;
  rcr_log("[native-window] setBuffersGeometry(%d, %d) ignored", w, h);
  return 0;
}

int rcr_anative_window_release(void *win) {
  (void)win;
  return 0;
}

/* ---------------------------- logcat to stderr ---------------------------- */

int rcr_android_log_write(int prio, const char *tag, const char *text) {
  static const char level[] = {'?', '?', 'V', 'D', 'I', 'W', 'E', 'F', 'S'};
  char lv = (prio >= 0 && prio <= 8) ? level[prio] : '?';
  fprintf(stderr, "[%c/%s] %s\n", lv, tag ? tag : "-", text ? text : "(null)");
  fflush(stderr);
  return 1;
}