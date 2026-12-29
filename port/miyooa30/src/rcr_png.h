#ifndef RCR_PNG_H
#define RCR_PNG_H
#include <stddef.h>
#include <stdint.h>
uint8_t *rcr_png_decode(const uint8_t *png, size_t size, unsigned *width, unsigned *height);
#endif
