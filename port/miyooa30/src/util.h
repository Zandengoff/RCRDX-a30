#ifndef A30_UTIL_COMPAT_H
#define A30_UTIL_COMPAT_H
#include "a30.h"
#define debugPrintf rcr_log
#define ARRAY_SIZE(x) ((int)(sizeof(x) / sizeof((x)[0])))
#endif
