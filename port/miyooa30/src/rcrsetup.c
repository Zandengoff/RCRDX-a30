/* rcrsetup.c -- first-run setup for Retro City Rampage DX on the A30.
 *
 * Reads the user's own RCRDX Android APK (com.vblank.RCRDX; the port needs
 * its lib/armeabi-v7a/libRCRDX.so), validates it, and installs:
 *
 *   libRCRDX.so            <- lib/armeabi-v7a/libRCRDX.so
 *   assets/                <- assets/ (gamedata_ios.bfp, audio_*.bap, ...)
 *   banner.png             <- res/drawable-xhdpi/banner.png (menu art source)
 *   classes.txt            <- the class names the APK defines (jni_core
 *                             uses it to answer FindClass faithfully)
 *
 * There is no OBB for this game: everything ships inside the APK (~10-17 MB),
 * so extraction takes seconds, not minutes. The APK is deleted after a
 * verified install unless RCR_KEEP_APK=1.
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "a30.h"
#include "rcr_setup_platform.h"
#include "rcr_setup_ui.h"
#include "rcr_png.h"
#include "rcr_zip.h"
#include "util.h"

static RcrSetupUi ui;
static int have_logo;
static unsigned current_percent;
static char current_phase[64];
static unsigned long long last_present;

static void chrome(void) {
  rcr_ui_rect(&ui, 0, 0, RCR_UI_W, 4, rcr_rgba(0, 255, 51, 255));
}

static void label(int x, int y, int scale, uint32_t color, const char *text) {
  rcr_ui_text(&ui, x + 2, y + 2, scale, rcr_rgba(0, 0, 0, 255), text);
  rcr_ui_text(&ui, x, y, scale, color, text);
}

static int file_exists(const char *p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISREG(st.st_mode);
}

static int dir_exists(const char *p) {
  struct stat st;
  return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void draw_progress(const char *file) {
  char line[96];
  rcr_ui_reset(&ui);
  chrome();
  label(24, 18, 2, rcr_rgba(0, 255, 51, 255), "FIRST-RUN SETUP");
  label(24, 46, 1, rcr_rgba(220, 236, 220, 255),
        "RETRO CITY RAMPAGE DX - APK INSTALL");

  snprintf(line, sizeof line, "%u%%", current_percent);
  label(24, 70, 4, rcr_rgba(0, 255, 51, 255), line);
  rcr_ui_progress(&ui, 24, 130, RCR_UI_W - 48, 28, current_percent);

  label(24, 172, 1, rcr_rgba(238, 246, 238, 255), current_phase);
  if (file && *file) {
    char name[64];
    snprintf(name, sizeof name, "%s", file);
    label(24, 198, 1, rcr_rgba(0, 255, 51, 255), name);
  }
  label(24, RCR_UI_H - 26, 1, rcr_rgba(0, 255, 51, 255), "RCRDX - A30 PORT");
  a30_ui_present(ui.pixels);
}

static void show_error(const char *title, const char *line1, const char *line2) {
  rcr_ui_reset(&ui);
  chrome();
  label(24, 30, 2, rcr_rgba(255, 92, 92, 255), title);
  label(24, 84, 1, rcr_rgba(238, 246, 238, 255), line1);
  if (line2)
    label(24, 108, 1, rcr_rgba(238, 246, 238, 255), line2);
  a30_ui_present(ui.pixels);
  a30_ui_wait(8000);
}

static void progress_cb(unsigned long long done, unsigned long long total,
                        const char *name, void *user) {
  (void)user;
  unsigned pct = total ? (unsigned)(done * 100ull / total) : 0;
  if (pct > 100)
    pct = 100;
  current_percent = pct;
  if (!current_phase[0] || !strcmp(current_phase, "PREPARING"))
    snprintf(current_phase, sizeof current_phase, "EXTRACTING APK");
  unsigned long long now = a30_ui_millis();
  if (now - last_present < 120 && pct != 100)
    return;
  last_present = now;
  draw_progress(name);
}

static char *find_apk(void) {
  static char path[1024];
  const char *env = getenv("RCR_SETUP_APK");
  if (env && *env) {
    snprintf(path, sizeof path, "%s", env);
    return file_exists(path) ? path : NULL;
  }
  DIR *d = opendir(".");
  if (!d)
    return NULL;
  struct dirent *e;
  char *found = NULL;
  while ((e = readdir(d)) != NULL) {
    size_t n = strlen(e->d_name);
    if (n > 4 && tolower((unsigned char)e->d_name[n - 4]) == '.' &&
        tolower((unsigned char)e->d_name[n - 3]) == 'a' &&
        tolower((unsigned char)e->d_name[n - 2]) == 'p' &&
        tolower((unsigned char)e->d_name[n - 1]) == 'k') {
      snprintf(path, sizeof path, "./%s", e->d_name);
      found = path;
      break;
    }
  }
  closedir(d);
  return found;
}

/* ---------------------------------------------------------- install steps */

static void load_background(const char *apk) {
  static const char *entries[] = {"res/drawable-xhdpi/banner.png",
                                  "res/drawable-hdpi/banner.png",
                                  "res/drawable/banner.png",
                                  "res/drawable-mdpi/banner.png",
                                  "res/drawable-nodpi/banner.png", NULL};
  for (int i = 0; entries[i]; i++) {
    size_t size = 0;
    uint8_t *png = rcr_zip_read(apk, entries[i], &size);
    if (!png)
      continue;
    unsigned w = 0, h = 0;
    uint8_t *rgba = rcr_png_decode(png, size, &w, &h);
    free(png);
    if (!rgba)
      continue;
    int ok = rcr_ui_background_image(&ui, rgba, w, h) == 0;
    free(rgba);
    if (ok) {
      rcr_log("[setup] background: %s (%ux%u)", entries[i], w, h);
      return;
    }
  }
  rcr_log("[setup] no usable banner.png in the APK; using solid background");
  rcr_ui_background_solid(&ui, rcr_rgba(10, 16, 10, 255));
}

static int move_file(const char *from, const char *to) {
  if (rename(from, to) == 0)
    return 0;
  /* cross-device fallback */
  FILE *in = fopen(from, "rb");
  if (!in)
    return -1;
  FILE *out = fopen(to, "wb");
  if (!out) {
    fclose(in);
    return -1;
  }
  char buf[65536];
  size_t n;
  int rc = 0;
  while ((n = fread(buf, 1, sizeof buf, in)) > 0) {
    if (fwrite(buf, 1, n, out) != n) {
      rc = -1;
      break;
    }
  }
  fclose(in);
  fclose(out);
  if (rc == 0)
    remove(from);
  return rc;
}

static int rmtree(const char *path) {
  DIR *d = opendir(path);
  if (!d)
    return 0;
  struct dirent *e;
  char child[1024];
  while ((e = readdir(d)) != NULL) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
      continue;
    snprintf(child, sizeof child, "%s/%s", path, e->d_name);
    struct stat st;
    if (stat(child, &st) == 0 && S_ISDIR(st.st_mode))
      rmtree(child);
    else
      remove(child);
  }
  closedir(d);
  return rmdir(path);
}

/* The APK's lib must be 32-bit ARM (armeabi-v7a). arm64-only builds cannot
 * run on the A30's Cortex-A7 -- say so instead of failing obscurely. */
static int check_lib_elf(const char *path) {
  unsigned char h[20];
  FILE *f = fopen(path, "rb");
  if (!f)
    return -1;
  size_t got = fread(h, 1, sizeof h, f);
  fclose(f);
  if (got < 20 || memcmp(h, "\177ELF", 4))
    return -1;
  if (h[4] != 1)
    return -2; /* not ELF32 */
  uint16_t machine = (uint16_t)(h[18] | (h[19] << 8));
  if (machine == 0xB7) /* EM_AARCH64 */
    return -3;
  if (machine != 40) /* EM_ARM */
    return -4;
  return 0;
}

static int install_library(const char *tmp) {
  char src[1024];
  snprintf(src, sizeof src, "%s/lib/armeabi-v7a/libRCRDX.so", tmp);
  if (!file_exists(src)) {
    /* Maybe a different lib dir layout; report what we saw. */
    rcr_log("[setup] %s not found in the APK", src);
    return -1;
  }
  int rc = check_lib_elf(src);
  if (rc == -3) {
    rcr_log("[setup] the APK's library is arm64-v8a: the A30 needs an "
            "armeabi-v7a build of Retro City Rampage DX");
    return -3;
  }
  if (rc != 0) {
    rcr_log("[setup] library is not a 32-bit ARM ELF (rc=%d)", rc);
    return -1;
  }
  if (move_file(src, "./libRCRDX.so") != 0) {
    rcr_log("[setup] cannot install libRCRDX.so: %s", strerror(errno));
    return -1;
  }
  chmod("./libRCRDX.so", 0755);
  rcr_log("[setup] installed libRCRDX.so");
  return 0;
}

static int install_assets(const char *tmp) {
  if (!dir_exists("./assets"))
    mkdir("./assets", 0777);
  char srcdir[1024];
  snprintf(srcdir, sizeof srcdir, "%s/assets", tmp);
  if (!dir_exists(srcdir)) {
    rcr_log("[setup] the APK has no assets/ directory");
    return -1;
  }
  DIR *d = opendir(srcdir);
  if (!d)
    return -1;
  struct dirent *e;
  int n = 0;
  while ((e = readdir(d)) != NULL) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
      continue;
    char from[1024], to[1024];
    snprintf(from, sizeof from, "%s/%s", srcdir, e->d_name);
    snprintf(to, sizeof to, "./assets/%s", e->d_name);
    if (move_file(from, to) == 0)
      n++;
  }
  closedir(d);
  rcr_log("[setup] installed %d asset files", n);
  return n > 0 ? 0 : -1;
}

static int install_banner(const char *tmp) {
  static const char *dirs[] = {"res/drawable-xhdpi", "res/drawable-hdpi",
                               "res/drawable", "res/drawable-mdpi",
                               "res/drawable-nodpi", NULL};
  char path[1024];
  for (int i = 0; dirs[i]; i++) {
    snprintf(path, sizeof path, "%s/%s/banner.png", tmp, dirs[i]);
    if (file_exists(path)) {
      if (move_file(path, "./banner.png") == 0) {
        rcr_log("[setup] installed banner.png from %s", dirs[i]);
        return 0;
      }
      return -1;
    }
  }
  rcr_log("[setup] no banner.png in res/ (menu art will stay default)");
  return 0; /* not fatal */
}

/* Scan classes.dex for the class descriptors the APK defines and write them
 * to classes.txt (jni_core answers FindClass from it). Descriptors look
 * like Lcom/vblank/Cloud; inside the dex string table. */
static int install_classes_txt(const char *tmp) {
  char dex[1024];
  snprintf(dex, sizeof dex, "%s/classes.dex", tmp);
  FILE *f = fopen(dex, "rb");
  if (!f) {
    rcr_log("[setup] no classes.dex in the APK; classes.txt skipped");
    return 0;
  }
  static char blob[4 * 1024 * 1024];
  size_t n = fread(blob, 1, sizeof blob - 1, f);
  fclose(f);
  blob[n] = 0;

  FILE *out = fopen("./classes.txt", "wb");
  if (!out) {
    rcr_log("[setup] cannot write classes.txt: %s", strerror(errno));
    return -1;
  }
  int written = 0;
  size_t i = 0;
  while (i < n) {
    if (blob[i] != 'L') {
      i++;
      continue;
    }
    size_t j = i + 1;
    while (j < n) {
      char c = blob[j];
      if (c == ';' || c == '(' || c == ')' || c == '[' || !isprint((unsigned char)c))
        break;
      if (!(isalnum((unsigned char)c) || c == '_' || c == '$' || c == '/'))
        break;
      j++;
    }
    if (j < n && blob[j] == ';' && j - i >= 4 && j - i <= 200) {
      /* bare JVM internal name: jni_core compares FindClass names (dots
       * already slashed) against these lines -- no L prefix, no semicolon */
      size_t len = j - i - 1; /* drop the leading 'L' */
      fwrite(blob + i + 1, 1, len, out);
      fputc('\n', out);
      written++;
      i = j + 1;
      continue;
    }
    i = j > i ? j : i + 1;
  }
  fclose(out);
  rcr_log("[setup] wrote classes.txt (%d descriptors)", written);
  return 0;
}

/* ------------------------------------------------------------------- main */

int rcr_setup_run(const char *dir) {
  if (dir && *dir && chdir(dir) != 0) {
    fprintf(stderr, "[setup] cannot enter %s: %s\n", dir, strerror(errno));
    return 1;
  }

  if (rcr_ui_init(&ui) != 0)
    return 1;
  if (a30_ui_open() != 0) {
    rcr_ui_free(&ui);
    return 1;
  }

  const char *apk = find_apk();
  if (!apk) {
    show_error("GAME APK NOT FOUND",
               "PLACE YOUR RETRO CITY RAMPAGE DX APK",
               "NEXT TO THE LAUNCHER (com.vblank.RCRDX)");
    rcr_ui_free(&ui);
    a30_ui_close();
    return 1;
  }
  rcr_log("[setup] APK: %s", apk);
  load_background(apk);

  current_percent = 0;
  snprintf(current_phase, sizeof current_phase, "PREPARING");
  draw_progress("");

  const char *tmp = ".apk-tmp";
  rmtree(tmp);
  mkdir(tmp, 0777);

  int rc = rcr_zip_extract(apk, tmp, progress_cb, NULL, 0);
  rcr_log("[setup] APK extraction rc=%d", rc);
  if (rc != 0) {
    snprintf(current_phase, sizeof current_phase, "APK IS NOT A VALID ZIP");
    show_error("EXTRACTION FAILED", "THE APK COULD NOT BE READ", apk);
    rmtree(tmp);
    rcr_ui_free(&ui);
    a30_ui_close();
    return 1;
  }

  current_percent = 100;
  snprintf(current_phase, sizeof current_phase, "INSTALLING GAME FILES");
  last_present = 0;
  draw_progress("");

  rc = install_library(tmp);
  if (rc == 0)
    rc = install_assets(tmp);
  if (rc == 0)
    install_banner(tmp);
  if (rc == 0)
    install_classes_txt(tmp);

  /* Verify the install before cleaning up. */
  if (rc == 0 &&
      (!file_exists("./libRCRDX.so") || !file_exists("./assets/gamedata_ios.bfp"))) {
    rcr_log("[setup] verification failed: libRCRDX.so or gamedata_ios.bfp missing");
    rc = -1;
  }
  if (rc == 0) {
    int baps = 0;
    DIR *d = opendir("./assets");
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
      size_t l = strlen(e->d_name);
      if (l > 4 && !strcmp(e->d_name + l - 4, ".bap"))
        baps++;
    }
    if (d)
      closedir(d);
    if (baps < 2) {
      rcr_log("[setup] verification failed: expected the audio .bap packs");
      rc = -1;
    }
  }

  rmtree(tmp);

  if (rc == 0) {
    current_percent = 100;
    snprintf(current_phase, sizeof current_phase, "INSTALL COMPLETE");
    draw_progress("");
    a30_ui_wait(1800);
    if (!getenv("RCR_KEEP_APK")) {
      if (remove(apk) != 0)
        rcr_log("[setup] could not delete %s: %s (remove it yourself)", apk,
                strerror(errno));
      else
        rcr_log("[setup] removed %s after a verified install", apk);
    }
  } else {
    show_error("INSTALL FAILED",
               rc == -3 ? "THE APK IS arm64-ONLY: GET AN ARMEABI-V7A BUILD"
                        : "CHECK THE APK VERSION AND FREE SPACE",
               "SEE /TMP/RCR-SETUP.LOG");
    a30_ui_wait(2000);
  }

  rcr_ui_free(&ui);
  a30_ui_close();
  return rc == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
  const char *dir = argc > 1 ? argv[1] : getenv("RCR_SETUP_DIR");
  return rcr_setup_run(dir);
}