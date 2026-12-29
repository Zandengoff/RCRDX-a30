/* Streaming ZIP extractor for the Android OBB/APK. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <zlib.h>

#include "rcr_zip.h"

#define EOCD_SIG 0x06054b50u
#define CD_SIG 0x02014b50u
#define LOCAL_SIG 0x04034b50u
#define IO_CHUNK 65536u

static uint16_t u16(const uint8_t *p) {
  return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t u32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

typedef struct {
  char *name;
  uint32_t method, csize, usize, local;
} ZipEntry;

static int mkdir_p(const char *path) {
  char tmp[1024];
  size_t n = strlen(path);
  if (n == 0 || n >= sizeof tmp)
    return -1;
  memcpy(tmp, path, n + 1);
  for (size_t i = 1; i < n; i++) {
    if (tmp[i] != '/')
      continue;
    tmp[i] = 0;
    if (mkdir(tmp, 0777) < 0 && errno != EEXIST)
      return -1;
    tmp[i] = '/';
  }
  if (mkdir(tmp, 0777) < 0 && errno != EEXIST)
    return -1;
  return 0;
}

static int safe_name(const char *name) {
  if (!name || !*name || name[0] == '/')
    return 0;
  if (strstr(name, ".."))
    return 0;
  return 1;
}

/* Read the central directory; caller frees names and array. */
static ZipEntry *read_cd(FILE *f, long file_size, uint32_t *count_out) {
  long limit = file_size > 0xffff + 22 ? file_size - (0xffff + 22) : 0;
  uint8_t tail[22];
  long eocd = -1;
  for (long i = file_size - 22; i >= limit; i--) {
    if (fseek(f, i, SEEK_SET) != 0 || fread(tail, 1, 22, f) != 22)
      break;
    if (u32(tail) == EOCD_SIG) {
      eocd = i;
      break;
    }
  }
  if (eocd < 0)
    return NULL;
  if (fseek(f, eocd, SEEK_SET) != 0 || fread(tail, 1, 22, f) != 22)
    return NULL;
  uint32_t count = u16(tail + 10);
  uint32_t cd_size = u32(tail + 12);
  uint32_t cd_off = u32(tail + 16);
  if (cd_off > (uint32_t)file_size || cd_size > (uint32_t)file_size - cd_off)
    return NULL;
  uint8_t *cd = malloc(cd_size ? cd_size : 1);
  if (!cd)
    return NULL;
  if (fseek(f, cd_off, SEEK_SET) != 0 ||
      fread(cd, 1, cd_size, f) != cd_size) {
    free(cd);
    return NULL;
  }
  ZipEntry *entries = calloc(count ? count : 1, sizeof *entries);
  if (!entries) {
    free(cd);
    return NULL;
  }
  uint32_t at = 0, n = 0;
  while (n < count && at + 46 <= cd_size && u32(cd + at) == CD_SIG) {
    ZipEntry *e = &entries[n];
    e->method = u16(cd + at + 10);
    e->csize = u32(cd + at + 20);
    e->usize = u32(cd + at + 24);
    uint16_t nlen = u16(cd + at + 28);
    uint16_t xlen = u16(cd + at + 30);
    uint16_t clen = u16(cd + at + 32);
    e->local = u32(cd + at + 42);
    if (at + 46u + nlen > cd_size)
      break;
    e->name = malloc((size_t)nlen + 1);
    if (!e->name)
      break;
    memcpy(e->name, cd + at + 46, nlen);
    e->name[nlen] = 0;
    n++;
    at += 46u + nlen + xlen + clen;
  }
  free(cd);
  *count_out = n;
  return entries;
}

static void free_cd(ZipEntry *entries, uint32_t count) {
  if (!entries)
    return;
  for (uint32_t i = 0; i < count; i++)
    free(entries[i].name);
  free(entries);
}

static int extract_entry(FILE *f, const ZipEntry *e, const char *dest,
                         rcr_zip_progress progress, void *user,
                         unsigned long long base, unsigned long long total) {
  if (!safe_name(e->name))
    return 0; /* skip unsafe name */
  size_t nlen = strlen(e->name), dlen = strlen(dest);
  if (dlen + 1 + nlen >= 1024)
    return -1;
  if (nlen && e->name[nlen - 1] == '/') {
    char dir[1024];
    memcpy(dir, dest, dlen);
    dir[dlen] = '/';
    memcpy(dir + dlen + 1, e->name, nlen + 1);
    mkdir_p(dir);
    return 0;
  }
  char path[1024];
  memcpy(path, dest, dlen);
  path[dlen] = '/';
  memcpy(path + dlen + 1, e->name, nlen + 1);
  char parent[1024];
  memcpy(parent, path, dlen + 1 + nlen + 1);
  char *slash = strrchr(parent, '/');
  if (slash) {
    *slash = 0;
    if (mkdir_p(parent) < 0)
      return -1;
  }
  if (fseek(f, (long)e->local, SEEK_SET) != 0)
    return -1;
  uint8_t lh[30];
  if (fread(lh, 1, 30, f) != 30 || u32(lh) != LOCAL_SIG)
    return -1;
  uint16_t n = u16(lh + 26), x = u16(lh + 28);
  if (fseek(f, (long)n + x, SEEK_CUR) != 0)
    return -1;

  FILE *out = fopen(path, "wb");
  if (!out)
    return -1;

  int result = 0;
  unsigned long long produced_total = 0;
  if (e->method == 0) {
    uint8_t buf[IO_CHUNK];
    uint32_t left = e->csize;
    while (left && result == 0) {
      size_t want = left < sizeof buf ? left : sizeof buf;
      size_t got = fread(buf, 1, want, f);
      if (got != want || fwrite(buf, 1, got, out) != got)
        result = -1;
      left -= (uint32_t)got;
      produced_total += got;
      if (progress)
        progress(base + produced_total, total, e->name, user);
    }
  } else if (e->method == 8) {
    z_stream z;
    memset(&z, 0, sizeof z);
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
      result = -1;
    uint8_t in[IO_CHUNK], outbuf[IO_CHUNK];
    uint32_t left = e->csize;
    while (result == 0 && left) {
      size_t want = left < sizeof in ? left : sizeof in;
      size_t got = fread(in, 1, want, f);
      if (got != want) {
        result = -1;
        break;
      }
      left -= (uint32_t)got;
      z.next_in = in;
      z.avail_in = (uInt)got;
      while (z.avail_in && result == 0) {
        z.next_out = outbuf;
        z.avail_out = sizeof outbuf;
        int rc = inflate(&z, Z_NO_FLUSH);
        if (rc != Z_OK && rc != Z_STREAM_END) {
          result = -1;
          break;
        }
        size_t produced = sizeof outbuf - z.avail_out;
        if (produced && fwrite(outbuf, 1, produced, out) != produced)
          result = -1;
        produced_total += produced;
        if (progress)
          progress(base + produced_total, total, e->name, user);
        if (rc == Z_STREAM_END)
          break;
      }
    }
    inflateEnd(&z);
  } else {
    result = -1;
  }
  if (fclose(out))
    result = -1;
  return result;
}

int rcr_zip_extract(const char *zip_path, const char *dest,
                    rcr_zip_progress progress, void *user, int max_entries) {
  FILE *f = fopen(zip_path, "rb");
  if (!f)
    return -1;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return -1;
  }
  long size = ftell(f);
  if (size <= 0) {
    fclose(f);
    return -1;
  }
  uint32_t count = 0;
  ZipEntry *entries = read_cd(f, size, &count);
  if (!entries) {
    fclose(f);
    return -1;
  }
  unsigned long long total = 0, done = 0;
  for (uint32_t i = 0; i < count; i++)
    if (entries[i].name[strlen(entries[i].name) ? strlen(entries[i].name) - 1 : 0] != '/')
      total += entries[i].usize;
  int result = 0, handled = 0;
  for (uint32_t i = 0; i < count && result == 0; i++) {
    ZipEntry *e = &entries[i];
    size_t n = strlen(e->name);
    if (n && e->name[n - 1] == '/') {
      size_t dlen = strlen(dest);
      char dir[1024];
      if (dlen + 1 + n >= sizeof dir)
        continue;
      memcpy(dir, dest, dlen);
      dir[dlen] = '/';
      memcpy(dir + dlen + 1, e->name, n + 1);
      mkdir_p(dir);
      continue;
    }
    if (max_entries > 0 && handled >= max_entries)
      break;
    if (progress)
      progress(done, total, e->name, user);
    result = extract_entry(f, e, dest, progress, user, done, total);
    done += e->usize;
    handled++;
  }
  if (progress)
    progress(done, total ? total : done, "", user);
  free_cd(entries, count);
  fclose(f);
  return result;
}

uint8_t *rcr_zip_read(const char *zip_path, const char *entry, size_t *size) {
  *size = 0;
  FILE *f = fopen(zip_path, "rb");
  if (!f)
    return NULL;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return NULL;
  }
  long len = ftell(f);
  uint32_t count = 0;
  ZipEntry *entries = len > 0 ? read_cd(f, len, &count) : NULL;
  if (!entries) {
    fclose(f);
    return NULL;
  }
  ZipEntry *hit = NULL;
  for (uint32_t i = 0; i < count; i++)
    if (!strcmp(entries[i].name, entry)) {
      hit = &entries[i];
      break;
    }
  uint8_t *result = NULL;
  if (hit && hit->usize && hit->usize <= 64u * 1024u * 1024u &&
      hit->csize <= (uint32_t)len) {
    if (fseek(f, (long)hit->local, SEEK_SET) == 0) {
      uint8_t lh[30];
      if (fread(lh, 1, 30, f) == 30 && u32(lh) == LOCAL_SIG) {
        uint16_t n = u16(lh + 26), x = u16(lh + 28);
        if (fseek(f, (long)n + x, SEEK_CUR) == 0) {
          uint8_t *packed = malloc(hit->csize ? hit->csize : 1);
          if (packed && fread(packed, 1, hit->csize, f) == hit->csize) {
            if (hit->method == 0) {
              result = packed;
              *size = hit->csize;
              packed = NULL;
            } else if (hit->method == 8) {
              uint8_t *plain = malloc(hit->usize);
              if (plain) {
                z_stream z;
                memset(&z, 0, sizeof z);
                if (inflateInit2(&z, -MAX_WBITS) == Z_OK) {
                  z.next_in = packed;
                  z.avail_in = hit->csize;
                  z.next_out = plain;
                  z.avail_out = hit->usize;
                  if (inflate(&z, Z_FINISH) == Z_STREAM_END &&
                      z.avail_out == 0) {
                    result = plain;
                    *size = hit->usize;
                    plain = NULL;
                  }
                  inflateEnd(&z);
                }
                free(plain);
              }
            }
          }
          free(packed);
        }
      }
    }
  }
  free_cd(entries, count);
  fclose(f);
  return result;
}
