/*
 * a30_shims.c -- keep the binary's glibc symbol requirements at <= 2.23.
 *
 * The cross toolchain links against a Debian buster (glibc 2.28) sysroot.
 * Some float math routines were versioned at GLIBC_2.27 in that libc, while
 * the A30 ships glibc 2.23.  Route those calls through the double-precision
 * routines, which are still GLIBC_2.4.
 */

#include <math.h>

float logf(float x)   { return (float)log((double)x); }
float log2f(float x)  { return (float)log2((double)x); }
float log10f(float x) { return (float)log10((double)x); }
float expf(float x)   { return (float)exp((double)x); }
float exp2f(float x)  { return (float)exp2((double)x); }
float powf(float x, float y) { return (float)pow((double)x, (double)y); }
float sinf(float x)   { return (float)sin((double)x); }
float cosf(float x)   { return (float)cos((double)x); }
float tanf(float x)   { return (float)tan((double)x); }
float asinf(float x)  { return (float)asin((double)x); }
float acosf(float x)  { return (float)acos((double)x); }
float atanf(float x)  { return (float)atan((double)x); }
float atan2f(float y, float x) { return (float)atan2((double)y, (double)x); }
float sinhf(float x)  { return (float)sinh((double)x); }
float coshf(float x)  { return (float)cosh((double)x); }
float tanhf(float x)  { return (float)tanh((double)x); }
float fmodf(float x, float y) { return (float)fmod((double)x, (double)y); }
