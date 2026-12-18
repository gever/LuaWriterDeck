#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "rlcd_font.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RLCD_PHYS_WIDTH   300
#define RLCD_PHYS_HEIGHT  400
#define RLCD_BUFFER_BYTES ((RLCD_PHYS_WIDTH * RLCD_PHYS_HEIGHT) / 8)

typedef enum {
    RLCD_ROTATION_LANDSCAPE = 0, /* 400 x 300 (default) */
    RLCD_ROTATION_PORTRAIT  = 1, /* 300 x 400 */
} rlcd_rotation_t;

esp_err_t rlcd_init(rlcd_rotation_t initial_rotation);

void rlcd_set_rotation(rlcd_rotation_t rotation);
rlcd_rotation_t rlcd_get_rotation(void);
uint16_t rlcd_width(void);
uint16_t rlcd_height(void);

void rlcd_clear(bool black);
void rlcd_set_pixel(int16_t x, int16_t y, bool black);
void rlcd_fill_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool black);
void rlcd_draw_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool black);
void rlcd_draw_hline(int16_t x, int16_t y, int16_t w, bool black);
void rlcd_draw_vline(int16_t x, int16_t y, int16_t h, bool black);

/** Draw a string at (x, y) top-left using the given font (or default if NULL). Returns x advance. */
int rlcd_draw_text(const rlcd_font_t *font, int16_t x, int16_t y, const char *text, bool black);

/** Push the framebuffer over SPI to the ST7305 panel. */
esp_err_t rlcd_flush(void);

#ifdef __cplusplus
}
#endif
