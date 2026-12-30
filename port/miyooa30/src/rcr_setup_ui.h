#ifndef RCR_SETUP_UI_H
#define RCR_SETUP_UI_H
#include <stdint.h>

#define RCR_UI_W 640
#define RCR_UI_H 480

typedef struct {
    uint32_t *pixels;
    uint32_t *background;
    uint32_t *logo;
    int logo_w, logo_h;
} RcrSetupUi;

int rcr_ui_init(RcrSetupUi *ui);
void rcr_ui_free(RcrSetupUi *ui);
void rcr_ui_reset(RcrSetupUi *ui);
void rcr_ui_clear(RcrSetupUi *ui, uint32_t color);
void rcr_ui_background_solid(RcrSetupUi *ui, uint32_t color);
int rcr_ui_background_image(RcrSetupUi *ui, const uint8_t *rgba, unsigned w, unsigned h);
void rcr_ui_rect(RcrSetupUi *ui, int x, int y, int w, int h, uint32_t color);
void rcr_ui_frame(RcrSetupUi *ui, int x, int y, int w, int h, int t, uint32_t color);
void rcr_ui_text(RcrSetupUi *ui, int x, int y, int scale, uint32_t color, const char *text);
int rcr_ui_text_width(const char *text, int scale);
void rcr_ui_text_center(RcrSetupUi *ui, int y, int scale, uint32_t color, const char *text);
void rcr_ui_logo(RcrSetupUi *ui, int x, int y, int width);
void rcr_ui_progress(RcrSetupUi *ui, int x, int y, int w, int h, unsigned percent);

static inline uint32_t rcr_rgba(unsigned r, unsigned g, unsigned b, unsigned a) {
    return (r & 255u) | ((g & 255u) << 8) | ((b & 255u) << 16) | ((a & 255u) << 24);
}
#endif
