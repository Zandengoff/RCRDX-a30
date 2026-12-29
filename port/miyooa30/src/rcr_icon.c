/* rcr_icon.c -- write the spruceOS menu artwork for this port.
 *
 * The A30 firmware has no usable `unzip`, so the launcher cannot pull artwork
 * out of the APK the way a desktop can.  This is the on-device equivalent of
 * the PaperBoat/Jet Set Radio A30 menu-art helpers: take the game's own
 * artwork and publish it next to the port folder as
 *   ../Imgs/<game folder>.png
 *   ../Imgs/<game folder>.qoi
 *
 * Retro City Rampage DX's APK ships its own banner.png (320x180 key art with
 * the RCRDX wordmark), a 16-colour paletted PNG; the host uses that banner
 * as the spruceOS menu artwork.
 */
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#include "a30.h"

#define ICON_MAX_DIM 4096

static uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put_be32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24);
  p[1] = (uint8_t)(v >> 16);
  p[2] = (uint8_t)(v >> 8);
  p[3] = (uint8_t)v;
}

/* --------------------------------------------------------------- png decode */

static int paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = p > a ? p - a : a - p;
  int pb = p > b ? p - b : b - p;
  int pc = p > c ? p - c : c - p;
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static uint8_t *read_file(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  if (fseek(f, 0, SEEK_END) != 0) {
    fclose(f);
    return NULL;
  }
  long n = ftell(f);
  if (n <= 0 || n > 64L * 1024L * 1024L) {
    fclose(f);
    return NULL;
  }
  rewind(f);
  uint8_t *data = malloc((size_t)n);
  if (!data) {
    fclose(f);
    return NULL;
  }
  if (fread(data, 1, (size_t)n, f) != (size_t)n) {
    free(data);
    fclose(f);
    return NULL;
  }
  fclose(f);
  *size = (size_t)n;
  return data;
}

/* Decode a non-interlaced 8-bit RGB/RGBA or indexed (palette) PNG.
 * Returns RGBA8 + dimensions. */
static uint8_t *png_to_rgba(const uint8_t *png, size_t size, unsigned *width,
                            unsigned *height) {
  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  if (size < 8 || memcmp(png, sig, 8))
    return NULL;
  size_t at = 8;
  unsigned w = 0, h = 0, depth = 0, color = 0, interlace = 0;
  uint8_t *idat = NULL;
  size_t idat_len = 0;
  int have_header = 0;
  uint8_t palette[256 * 3];
  uint8_t pal_alpha[256];
  size_t pal_entries = 0;
  memset(palette, 0, sizeof palette);
  memset(pal_alpha, 255, sizeof pal_alpha);

  while (at + 12 <= size) {
    uint32_t len = be32(png + at);
    const uint8_t *type = png + at + 4;
    if (len > size - at - 12)
      break;
    const uint8_t *data = png + at + 8;
    if (!memcmp(type, "IHDR", 4) && len >= 13) {
      w = be32(data);
      h = be32(data + 4);
      depth = data[8];
      color = data[9];
      interlace = data[12];
      have_header = 1;
    } else if (!memcmp(type, "PLTE", 4)) {
      size_t n = len / 3;
      if (n > 256)
        n = 256;
      memcpy(palette, data, n * 3);
      pal_entries = n;
    } else if (!memcmp(type, "tRNS", 4)) {
      size_t n = len;
      if (n > 256)
        n = 256;
      memcpy(pal_alpha, data, n);
    } else if (!memcmp(type, "IDAT", 4)) {
      uint8_t *grown = realloc(idat, idat_len + len);
      if (!grown)
        break;
      idat = grown;
      memcpy(idat + idat_len, data, len);
      idat_len += len;
    } else if (!memcmp(type, "IEND", 4)) {
      break;
    }
    at += 12u + len;
  }

  int is_palette = color == 3;
  if (!have_header || !idat_len || depth != 8 || interlace != 0 || w == 0 ||
      h == 0 || w > ICON_MAX_DIM || h > ICON_MAX_DIM ||
      (color != 2 && color != 6 && color != 3) ||
      (is_palette && pal_entries == 0)) {
    free(idat);
    return NULL;
  }

  unsigned channels = color == 6 ? 4 : color == 2 ? 3 : 1;
  size_t stride = (size_t)w * channels;
  size_t raw_size = (stride + 1) * h;
  uint8_t *raw = malloc(raw_size);
  uint8_t *rgba = malloc((size_t)w * h * 4);
  uint8_t *prev = calloc(stride, 1);
  uint8_t *line = calloc(stride, 1);
  if (!raw || !rgba || !prev || !line) {
    free(raw);
    free(rgba);
    free(prev);
    free(line);
    free(idat);
    return NULL;
  }
  uLongf got = raw_size;
  if (uncompress(raw, &got, idat, idat_len) != Z_OK || got != raw_size) {
    free(raw);
    free(rgba);
    free(prev);
    free(idat);
    return NULL;
  }
  free(idat);

  for (unsigned y = 0; y < h; y++) {
    uint8_t *row = raw + (stride + 1) * y;
    uint8_t filter = row[0];
    const uint8_t *src = row + 1;
    if (filter > 4) {
      free(prev);
      free(line);
      free(raw);
      free(rgba);
      return NULL;
    }
    for (size_t x = 0; x < stride; x++) {
      int a = x >= channels ? line[x - channels] : 0;
      int b = prev[x];
      int c = x >= channels ? prev[x - channels] : 0;
      int v = src[x];
      if (filter == 1)
        v += a;
      else if (filter == 2)
        v += b;
      else if (filter == 3)
        v += (a + b) / 2;
      else if (filter == 4)
        v += paeth(a, b, c);
      line[x] = (uint8_t)v;
    }
    for (unsigned x = 0; x < w; x++) {
      uint8_t *out = rgba + ((size_t)y * w + x) * 4;
      const uint8_t *p = line + (size_t)x * channels;
      if (is_palette) {
        unsigned idx = p[0];
        if (idx < pal_entries) {
          out[0] = palette[idx * 3];
          out[1] = palette[idx * 3 + 1];
          out[2] = palette[idx * 3 + 2];
          out[3] = pal_alpha[idx];
        } else {
          out[0] = out[1] = out[2] = 0;
          out[3] = 255;
        }
      } else {
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = channels == 4 ? p[3] : 255;
      }
    }
    memcpy(prev, line, stride);
  }
  free(prev);
  free(line);
  free(raw);
  *width = w;
  *height = h;
  return rgba;
}

/* -------------------------------------------------------------- png encode */

static int png_chunk(FILE *f, const char *type, const uint8_t *data,
                     uint32_t len) {
  uint8_t head[8], crc[4];
  put_be32(head, len);
  memcpy(head + 4, type, 4);
  if (fwrite(head, 1, sizeof head, f) != sizeof head)
    return -1;
  if (len && fwrite(data, 1, len, f) != len)
    return -1;
  uLong sum = crc32(0L, (const Bytef *)type, 4);
  if (len)
    sum = crc32(sum, data, len);
  put_be32(crc, (uint32_t)sum);
  return fwrite(crc, 1, sizeof crc, f) == sizeof crc ? 0 : -1;
}

static int write_png(const char *path, unsigned w, unsigned h,
                     const uint8_t *rgba) {
  size_t stride = (size_t)w * 4;
  size_t raw_size = (stride + 1) * h;
  uint8_t *raw = malloc(raw_size);
  uLongf zlen = compressBound(raw_size);
  uint8_t *z = malloc(zlen);
  if (!raw || !z) {
    free(raw);
    free(z);
    return -1;
  }
  for (unsigned y = 0; y < h; y++) {
    uint8_t *row = raw + (stride + 1) * y;
    row[0] = 0;
    memcpy(row + 1, rgba + (size_t)y * stride, stride);
  }
  if (compress2(z, &zlen, raw, raw_size, 6) != Z_OK) {
    free(raw);
    free(z);
    return -1;
  }
  free(raw);

  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  uint8_t ihdr[13];
  put_be32(ihdr, w);
  put_be32(ihdr + 4, h);
  ihdr[8] = 8;
  ihdr[9] = 6; /* RGBA */
  ihdr[10] = ihdr[11] = ihdr[12] = 0;

  FILE *f = fopen(path, "wb");
  int ok = f && fwrite(sig, 1, sizeof sig, f) == sizeof sig &&
           png_chunk(f, "IHDR", ihdr, sizeof ihdr) == 0 &&
           png_chunk(f, "IDAT", z, (uint32_t)zlen) == 0 &&
           png_chunk(f, "IEND", NULL, 0) == 0;
  if (f && fclose(f))
    ok = 0;
  free(z);
  return ok ? 0 : -1;
}

static int write_qoi(const char *path, unsigned w, unsigned h,
                     const uint8_t *rgba) {
  FILE *f = fopen(path, "wb");
  if (!f)
    return -1;
  uint8_t header[14] = {'q', 'o', 'i', 'f', 0, 0, 0, 0, 0, 0, 0, 0, 4, 0};
  put_be32(header + 4, w);
  put_be32(header + 8, h);
  int ok = fwrite(header, 1, sizeof header, f) == sizeof header;
  for (size_t i = 0; ok && i < (size_t)w * h; i++) {
    uint8_t op[5] = {0xff, rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2],
                     rgba[i * 4 + 3]};
    ok = fwrite(op, 1, sizeof op, f) == sizeof op;
  }
  static const uint8_t end[8] = {0, 0, 0, 0, 0, 0, 0, 1};
  if (ok && fwrite(end, 1, sizeof end, f) != sizeof end)
    ok = 0;
  if (fclose(f))
    ok = 0;
  return ok ? 0 : -1;
}

/* Published once and left alone: regenerating on every boot would fight
 * the user's spruceOS menu cache. */
static int already_published(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return 0;
  uint8_t head[8];
  static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
  int ok = fread(head, 1, sizeof head, f) == sizeof head && !memcmp(head, sig, 8);
  fclose(f);
  return ok;
}

/* --------------------------------------------------------------- entrypoint */

int rcr_icon_ensure(const char *dir) {
  if (!dir || !*dir)
    return 0;

  const char *base = strrchr(dir, '/');
  base = base && base[1] ? base + 1 : dir;
  char folder[256];
  snprintf(folder, sizeof folder, "%s", base);

  char imgs[2 * PATH_MAX];
  snprintf(imgs, sizeof imgs, "%s/../Imgs", dir);
  size_t path_len = strlen(imgs) + strlen(folder) + 8;
  char *png_path = malloc(path_len);
  char *qoi_path = malloc(path_len);
  if (!png_path || !qoi_path) {
    free(png_path);
    free(qoi_path);
    return 0;
  }
  snprintf(png_path, path_len, "%s/%s.png", imgs, folder);
  snprintf(qoi_path, path_len, "%s/%s.qoi", imgs, folder);

  if (already_published(png_path)) {
    free(png_path);
    free(qoi_path);
    return 0; /* already published */
  }

  char source[2 * PATH_MAX];
  snprintf(source, sizeof source, "%s/banner.png", dir);
  size_t png_size = 0;
  uint8_t *png = read_file(source, &png_size);
  if (!png) {
    rcr_log("[icon] %s is missing; keeping the existing menu artwork", source);
    free(png_path);
    free(qoi_path);
    return 0;
  }

  unsigned w = 0, h = 0;
  uint8_t *rgba = png_to_rgba(png, png_size, &w, &h);
  free(png);
  if (!rgba) {
    rcr_log("[icon] could not decode %s", source);
    free(png_path);
    free(qoi_path);
    return 0;
  }

  /* Fit-scale the whole banner into a 304 px box, preserving aspect: the
   * APK's title art is wide (wordmark + key art) and a square crop would
   * cut the logo off. */
  unsigned cw = w, ch = h;
  if (w > 304 || h > 304) {
    double s = 304.0 / (double)(w > h ? w : h);
    cw = (unsigned)(w * s + 0.5);
    ch = (unsigned)(h * s + 0.5);
    if (!cw)
      cw = 1;
    if (!ch)
      ch = 1;
  }
  uint8_t *logo = malloc((size_t)cw * ch * 4);
  if (!logo) {
    free(rgba);
    free(png_path);
    free(qoi_path);
    return 0;
  }
  for (unsigned y = 0; y < ch; y++) {
    unsigned sy = (unsigned)((uint64_t)y * h / ch);
    if (sy >= h)
      sy = h - 1;
    for (unsigned x = 0; x < cw; x++) {
      unsigned sx = (unsigned)((uint64_t)x * w / cw);
      if (sx >= w)
        sx = w - 1;
      const uint8_t *p = rgba + ((size_t)sy * w + sx) * 4;
      uint8_t *o = logo + ((size_t)y * cw + x) * 4;
      o[0] = p[0]; o[1] = p[1]; o[2] = p[2]; o[3] = p[3];
    }
  }
  free(rgba);

  if (mkdir(imgs, 0777) < 0 && errno != EEXIST) {
    rcr_log("[icon] cannot create %s: %s", imgs, strerror(errno));
    free(logo);
    free(png_path);
    free(qoi_path);
    return 0;
  }

  int png_ok = write_png(png_path, cw, ch, logo) == 0;
  int qoi_ok = write_qoi(qoi_path, cw, ch, logo) == 0;
  free(logo);

  if (png_ok)
    rcr_log("[icon] wrote %s%s", png_path, qoi_ok ? " and .qoi" : "");
  else
    rcr_log("[icon] could not write %s", png_path);
  free(png_path);
  free(qoi_path);
  return png_ok ? 1 : 0;
}
