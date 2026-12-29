/* config.c -- optional config.ini for the A30 host.  Defaults are the
 * 30 FPS/640x480 target; nothing here is required for a first run. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "a30.h"

#define CFG_MAX 128
typedef struct {
  char section[32];
  char key[48];
  char value[128];
} CfgEntry;

static CfgEntry g_cfg[CFG_MAX];
static int g_ncfg;
static int g_loaded;

static void trim(char *s) {
  char *p = s;
  while (*p && isspace((unsigned char)*p)) p++;
  if (p != s) memmove(s, p, strlen(p) + 1);
  size_t n = strlen(s);
  while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
}

static CfgEntry *find(const char *section, const char *key) {
  for (int i = 0; i < g_ncfg; i++)
    if (!strcasecmp(g_cfg[i].section, section) && !strcasecmp(g_cfg[i].key, key))
      return &g_cfg[i];
  return NULL;
}

int rcr_config_load(const char *root) {
  g_loaded = 1;
  char path[640];
  snprintf(path, sizeof path, "%s/config.ini", root ? root : ".");
  FILE *f = fopen(path, "r");
  if (!f) {
    rcr_log("[config] no %s; using defaults", path);
    return 0;
  }
  char line[512], section[32] = "game";
  while (fgets(line, sizeof line, f)) {
    char *p = strchr(line, '#');
    if (p) *p = 0;
    p = strchr(line, ';');
    if (p) *p = 0;
    trim(line);
    if (!line[0]) continue;
    if (line[0] == '[') {
      char *e = strchr(line, ']');
      if (e) { *e = 0; snprintf(section, sizeof section, "%s", line + 1); trim(section); }
      continue;
    }
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = 0;
    char *k = line, *v = eq + 1;
    trim(k); trim(v);
    if (g_ncfg >= CFG_MAX) break;
    CfgEntry *e = &g_cfg[g_ncfg++];
    snprintf(e->section, sizeof e->section, "%s", section);
    snprintf(e->key, sizeof e->key, "%s", k);
    snprintf(e->value, sizeof e->value, "%s", v);
  }
  fclose(f);
  rcr_log("[config] loaded %d entries from %s", g_ncfg, path);
  return 0;
}

const char *rcr_config_text(const char *section, const char *key, const char *def) {
  if (!g_loaded) rcr_config_load(g_data_path);
  CfgEntry *e = find(section, key);
  return e ? e->value : def;
}

int rcr_config_int(const char *section, const char *key, int def) {
  const char *v = rcr_config_text(section, key, NULL);
  return v && *v ? (int)strtol(v, NULL, 0) : def;
}

int rcr_config_bool(const char *section, const char *key, int def) {
  const char *v = rcr_config_text(section, key, NULL);
  if (!v || !*v) return def;
  if (!strcasecmp(v, "true") || !strcasecmp(v, "yes") || !strcmp(v, "1")) return 1;
  if (!strcasecmp(v, "false") || !strcasecmp(v, "no") || !strcmp(v, "0")) return 0;
  return def;
}

float rcr_config_float(const char *section, const char *key, float def) {
  const char *v = rcr_config_text(section, key, NULL);
  return v && *v ? strtof(v, NULL) : def;
}
