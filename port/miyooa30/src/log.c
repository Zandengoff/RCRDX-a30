/* log.c -- A30 host log.  RAM-backed by default (/tmp/rcr.log): no SD-card
 * writes during play.  The launcher may set RCR_LOG. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#include "a30.h"

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_log_fp;
static int g_log_quiet;
static char g_log_path[512];

static FILE *log_file(void) {
  if (g_log_fp)
    return g_log_fp;
  const char *p = getenv("RCR_LOG");
  if (!p || !*p)
    p = "/tmp/rcr.log";
  snprintf(g_log_path, sizeof g_log_path, "%s", p);
  g_log_fp = fopen(g_log_path, "w");
  if (!g_log_fp)
    g_log_fp = stderr;
  setvbuf(g_log_fp, NULL, _IOLBF, 0);
  return g_log_fp;
}

void rcr_log(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  pthread_mutex_lock(&g_log_lock);
  FILE *f = log_file();
  if (f && !g_log_quiet) {
    vfprintf(f, fmt, ap);
    fputc('\n', f);
  }
  va_end(ap);
  pthread_mutex_unlock(&g_log_lock);
}

void rcr_log_set_quiet(int quiet) {
  pthread_mutex_lock(&g_log_lock);
  g_log_quiet = quiet;
  if (quiet && g_log_fp && g_log_fp != stderr)
    fflush(g_log_fp);
  pthread_mutex_unlock(&g_log_lock);
}

void rcr_log_flush(void) {
  pthread_mutex_lock(&g_log_lock);
  if (g_log_fp)
    fflush(g_log_fp);
  pthread_mutex_unlock(&g_log_lock);
}

void rcr_fatal(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  pthread_mutex_lock(&g_log_lock);
  FILE *f = log_file();
  if (f) {
    fprintf(f, "\nFATAL: ");
    vfprintf(f, fmt, ap);
    fputc('\n', f);
    fflush(f);
  }
  va_end(ap);
  pthread_mutex_unlock(&g_log_lock);
  fprintf(stderr, "FATAL: ");
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fputc('\n', stderr);
  fflush(stderr);
  _exit(1);
}
