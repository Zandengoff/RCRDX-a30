#ifndef A30_SETUP_PLATFORM_H
#define A30_SETUP_PLATFORM_H

#include <stdint.h>

enum {
    A30_INPUT_UP      = 1 << 0,
    A30_INPUT_DOWN    = 1 << 1,
    A30_INPUT_LEFT    = 1 << 2,
    A30_INPUT_RIGHT   = 1 << 3,
    A30_INPUT_CONFIRM = 1 << 4,
    A30_INPUT_CANCEL  = 1 << 5,
    A30_INPUT_QUIT    = 1 << 6
};

int a30_ui_open(void);
void a30_ui_close(void);
void a30_ui_present(const unsigned int *rgba);
unsigned a30_ui_input(void);
void a30_ui_wait(int milliseconds);
unsigned long long a30_ui_millis(void);

#endif
