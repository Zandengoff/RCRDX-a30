/* Minimal PNG decoder for the un-interlaced 8-bit RGB/RGBA/indexed images
 * used by the Android data.  Returns malloc'd RGBA8. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "rcr_png.h"

#define ICON_MAX_DIM 4096

static uint32_t be32(const uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
         ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}
static int paeth(int a, int b, int c) {
  int p = a + b - c;
  int pa = p > a ? p - a : a - p;
  int pb = p > b ? p - b : b - p;
  int pc = p > c ? p - c : c - p;
  return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/* Decode a non-interlaced 8-bit RGB/RGBA PNG.  Returns RGBA8 + dimensions. */
uint8_t *rcr_png_decode(const uint8_t *png, size_t size, unsigned *width,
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


