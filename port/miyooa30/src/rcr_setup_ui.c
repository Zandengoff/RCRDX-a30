/* First-run setup renderer: dark screen, game graffiti background, logo and
 * green progress bar, styled after the JGR Portable A30 setup. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rcr_setup_ui.h"

static inline uint32_t px(unsigned r, unsigned g, unsigned b, unsigned a) {
    return (r & 255u) | ((g & 255u) << 8) | ((b & 255u) << 16) | ((a & 255u) << 24);
}
static inline unsigned red(uint32_t c) { return c & 255u; }
static inline unsigned green(uint32_t c) { return (c >> 8) & 255u; }
static inline unsigned blue(uint32_t c) { return (c >> 16) & 255u; }
static inline unsigned alpha(uint32_t c) { return (c >> 24) & 255u; }

static void blend(uint32_t *dst, uint32_t src, unsigned opacity) {
    unsigned sa = alpha(src) * opacity / 255u;
    if (!sa) return;
    if (sa >= 255u) { *dst = src | 0xff000000u; return; }
    unsigned ia = 255u - sa;
    unsigned r = (red(src) * sa + red(*dst) * ia) / 255u;
    unsigned g = (green(src) * sa + green(*dst) * ia) / 255u;
    unsigned b = (blue(src) * sa + blue(*dst) * ia) / 255u;
    *dst = px(r, g, b, 255);
}
static void put(RcrSetupUi *ui, int x, int y, uint32_t color) {
    if (x < 0 || y < 0 || x >= RCR_UI_W || y >= RCR_UI_H) return;
    blend(&ui->pixels[y * RCR_UI_W + x], color, 255);
}

static const char MICRO_CHARSET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:.-!/_";
static const char *MICRO_GLYPHS[][7] = {
    { "..#..", ".#.#.", "#...#", "#...#", "#####", "#...#", "#...#" },
    { "####.", "#...#", "#...#", "####.", "#...#", "#...#", "####." },
    { ".###.", "#...#", "#....", "#....", "#....", "#...#", ".###." },
    { "####.", "#...#", "#...#", "#...#", "#...#", "#...#", "####." },
    { "#####", "#....", "#....", "####.", "#....", "#....", "#####" },
    { "#####", "#....", "#....", "####.", "#....", "#....", "#...." },
    { ".###.", "#...#", "#....", "#.###", "#...#", "#...#", ".###." },
    { "#...#", "#...#", "#...#", "#####", "#...#", "#...#", "#...#" },
    { "#####", "..#..", "..#..", "..#..", "..#..", "..#..", "#####" },
    { "..###", "...#.", "...#.", "...#.", "...#.", "#..#.", ".##.." },
    { "#...#", "#..#.", "#.#..", "##...", "#.#..", "#..#.", "#...#" },
    { "#....", "#....", "#....", "#....", "#....", "#....", "#####" },
    { "#...#", "##.##", "#.#.#", "#.#.#", "#...#", "#...#", "#...#" },
    { "#...#", "##..#", "#.#.#", "#..##", "#...#", "#...#", "#...#" },
    { ".###.", "#...#", "#...#", "#...#", "#...#", "#...#", ".###." },
    { "####.", "#...#", "#...#", "####.", "#....", "#....", "#...." },
    { ".###.", "#...#", "#...#", "#...#", "#.#.#", "#..#.", ".##.#" },
    { "####.", "#...#", "#...#", "####.", "#.#..", "#..#.", "#...#" },
    { ".####", "#....", "#....", ".###.", "....#", "....#", "####." },
    { "#####", "..#..", "..#..", "..#..", "..#..", "..#..", "..#.." },
    { "#...#", "#...#", "#...#", "#...#", "#...#", "#...#", ".###." },
    { "#...#", "#...#", "#...#", "#...#", "#...#", ".#.#.", "..#.." },
    { "#...#", "#...#", "#...#", "#.#.#", "#.#.#", "##.##", "#...#" },
    { "#...#", "#...#", ".#.#.", "..#..", ".#.#.", "#...#", "#...#" },
    { "#...#", "#...#", ".#.#.", "..#..", "..#..", "..#..", "..#.." },
    { "#####", "....#", "...#.", "..#..", ".#...", "#....", "#####" },
    { ".###.", "#...#", "#..##", "#.#.#", "##..#", "#...#", ".###." },
    { "..#..", ".##..", "..#..", "..#..", "..#..", "..#..", "#####" },
    { ".###.", "#...#", "....#", "...#.", "..#..", ".#...", "#####" },
    { ".###.", "#...#", "....#", "..##.", "....#", "#...#", ".###." },
    { "...#.", "..##.", ".#.#.", "#..#.", "#####", "...#.", "...#." },
    { "#####", "#....", "####.", "....#", "....#", "#...#", ".###." },
    { ".###.", "#....", "####.", "#...#", "#...#", "#...#", ".###." },
    { "#####", "....#", "...#.", "..#..", "..#..", "..#..", "..#.." },
    { ".###.", "#...#", "#...#", ".###.", "#...#", "#...#", ".###." },
    { ".###.", "#...#", "#...#", ".####", "....#", "....#", ".###." },
    { ".....", "..#..", "..#..", ".....", "..#..", "..#..", "....." },
    { ".....", ".....", ".....", ".....", ".....", ".##..", ".##.." },
    { ".....", ".....", ".....", ".###.", ".....", ".....", "....." },
    { "..#..", "..#..", "..#..", "..#..", "..#..", ".....", "..#.." },
    { "....#", "...#.", "..#..", ".#...", "#....", ".....", "....." },
    { ".....", ".....", ".....", ".....", ".....", ".....", "#####" },
};


static int micro_index(char c) {
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    const char *p = c ? strchr(MICRO_CHARSET, c) : NULL;
    return p ? (int)(p - MICRO_CHARSET) : -1;
}
static void draw_micro(RcrSetupUi *ui, int x, int y, int scale, uint32_t color, char c) {
    int index = micro_index(c);
    if (index < 0) return;
    for (int row = 0; row < 7; row++)
        for (int col = 0; col < 5; col++)
            if (MICRO_GLYPHS[index][row][col] == '#')
                for (int sy = 0; sy < scale; sy++)
                    for (int sx = 0; sx < scale; sx++)
                        put(ui, x + col * scale + sx, y + row * scale + sy, color);
}

int rcr_ui_init(RcrSetupUi *ui) {
    memset(ui, 0, sizeof *ui);
    ui->pixels = calloc((size_t)RCR_UI_W * RCR_UI_H, 4);
    ui->background = calloc((size_t)RCR_UI_W * RCR_UI_H, 4);
    if (!ui->pixels || !ui->background) return -1;
    rcr_ui_background_solid(ui, rcr_rgba(10, 16, 10, 255));
    return 0;
}
void rcr_ui_free(RcrSetupUi *ui) {
    free(ui->pixels); free(ui->background); free(ui->logo);
    memset(ui, 0, sizeof *ui);
}
void rcr_ui_clear(RcrSetupUi *ui, uint32_t color) {
    for (int i = 0; i < RCR_UI_W * RCR_UI_H; i++) ui->pixels[i] = color;
}
void rcr_ui_reset(RcrSetupUi *ui) {
    memcpy(ui->pixels, ui->background, (size_t)RCR_UI_W * RCR_UI_H * 4);
}
void rcr_ui_background_solid(RcrSetupUi *ui, uint32_t color) {
    for (int i = 0; i < RCR_UI_W * RCR_UI_H; i++) ui->background[i] = color | 0xff000000u;
    rcr_ui_reset(ui);
}
int rcr_ui_background_image(RcrSetupUi *ui, const uint8_t *rgba, unsigned w, unsigned h) {
    if (!ui || !rgba || !w || !h) return -1;
    uint32_t base = rcr_rgba(10, 16, 10, 255);
    for (int i = 0; i < RCR_UI_W * RCR_UI_H; i++) ui->background[i] = base;
    unsigned tw = RCR_UI_W;
    unsigned th = (unsigned)((uint64_t)h * tw / w);
    if (th > RCR_UI_H) {
        th = RCR_UI_H;
        tw = (unsigned)((uint64_t)w * th / h);
    }
    if (!tw || !th) return -1;
    int ox = (RCR_UI_W - (int)tw) / 2;
    int oy = (RCR_UI_H - (int)th) / 2;
    /* Dim the artwork slightly so the setup text stays readable on top. */
    const unsigned dim = 185;
    const unsigned keep = 255 - dim;
    for (unsigned y = 0; y < th; y++) {
        unsigned sy = (unsigned)((uint64_t)y * h / th);
        if (sy >= h) sy = h - 1;
        for (unsigned x = 0; x < tw; x++) {
            unsigned sx = (unsigned)((uint64_t)x * w / tw);
            if (sx >= w) sx = w - 1;
            const uint8_t *s = rgba + ((size_t)sy * w + sx) * 4;
            unsigned a = s[3];
            unsigned r = (s[0] * a + 10u * (255u - a)) / 255u;
            unsigned g = (s[1] * a + 16u * (255u - a)) / 255u;
            unsigned b = (s[2] * a + 10u * (255u - a)) / 255u;
            r = (r * dim + 10u * keep) / 255u;
            g = (g * dim + 16u * keep) / 255u;
            b = (b * dim + 10u * keep) / 255u;
            ui->background[(oy + (int)y) * RCR_UI_W + ox + (int)x] =
                px(r, g, b, 255);
        }
    }
    rcr_ui_reset(ui);
    return 0;
}
void rcr_ui_rect(RcrSetupUi *ui, int x, int y, int w, int h, uint32_t color) {
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++) put(ui, xx, yy, color);
}
void rcr_ui_frame(RcrSetupUi *ui, int x, int y, int w, int h, int t, uint32_t color) {
    rcr_ui_rect(ui, x, y, w, t, color);
    rcr_ui_rect(ui, x, y + h - t, w, t, color);
    rcr_ui_rect(ui, x, y, t, h, color);
    rcr_ui_rect(ui, x + w - t, y, t, h, color);
}
int rcr_ui_text_width(const char *text, int scale) {
    if (!text) return 0;
    if (scale < 1) scale = 1;
    return (int)strlen(text) * 6 * scale;
}
void rcr_ui_text(RcrSetupUi *ui, int x, int y, int scale, uint32_t color, const char *text) {
    if (!ui || !text || scale < 1) return;
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        draw_micro(ui, cx, y, scale, color, (char)*p);
        cx += 6 * scale;
    }
}
void rcr_ui_text_center(RcrSetupUi *ui, int y, int scale, uint32_t color, const char *text) {
    int w = rcr_ui_text_width(text, scale);
    rcr_ui_text(ui, (RCR_UI_W - w) / 2, y, scale, color, text);
}
void rcr_ui_logo(RcrSetupUi *ui, int x, int y, int width) {
    if (!ui->logo || ui->logo_w <= 0 || ui->logo_h <= 0 || width <= 0) return;
    int height = width * ui->logo_h / ui->logo_w;
    for (int dy = 0; dy < height; dy++) {
        int sy = dy * ui->logo_h / height;
        for (int dx = 0; dx < width; dx++) {
            int sx = dx * ui->logo_w / width;
            uint32_t s = ui->logo[sy * ui->logo_w + sx];
            if (!alpha(s)) continue;
            if (x + dx < 0 || y + dy < 0 || x + dx >= RCR_UI_W || y + dy >= RCR_UI_H) continue;
            blend(&ui->pixels[(y + dy) * RCR_UI_W + x + dx], s, 255);
        }
    }
}
void rcr_ui_progress(RcrSetupUi *ui, int x, int y, int w, int h, unsigned percent) {
    if (percent > 100) percent = 100;
    rcr_ui_rect(ui, x, y, w, h, px(2, 12, 6, 255));
    rcr_ui_frame(ui, x, y, w, h, 2, px(0, 78, 22, 255));
    int inner = w - 8;
    int fill = inner * (int)percent / 100;
    if (fill > 0) {
        rcr_ui_rect(ui, x + 4, y + 4, fill, h - 8, px(0, 255, 51, 255));
        rcr_ui_rect(ui, x + 4, y + 4, fill, 2, px(160, 255, 170, 255));
    }
    if (fill < inner) rcr_ui_rect(ui, x + 4 + fill, y + 3, 2, h - 6, px(0, 255, 51, 255));
}
