#include "st7305_rlcd.h"

#include <string.h>

#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "st7305_rlcd";

static esp_lcd_panel_io_handle_t s_io_handle = NULL;
static uint8_t *s_fbs[2] = {NULL, NULL};
static uint8_t s_draw_idx = 0;
static uint8_t *s_screen_fb = NULL;
static uint8_t *s_canvas_fb = NULL;
static bool s_target_canvas = false;
static uint8_t *s_fb = NULL;
static SemaphoreHandle_t s_dma_done_sem = NULL;
static SemaphoreHandle_t s_te_sem = NULL;
static bool s_te_enabled = false;
static rlcd_rotation_t s_rotation = RLCD_ROTATION_LANDSCAPE;
static uint16_t s_width = 400;
static uint16_t s_height = 300;

IRAM_ATTR static bool on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                          esp_lcd_panel_io_event_data_t *edata,
                                          void *user_ctx)
{
    (void)panel_io;
    (void)edata;
    (void)user_ctx;
    BaseType_t hpw = pdFALSE;
    if (s_dma_done_sem != NULL) {
        xSemaphoreGiveFromISR(s_dma_done_sem, &hpw);
    }
    return hpw == pdTRUE;
}

IRAM_ATTR static void te_gpio_isr(void *arg)
{
    (void)arg;
    BaseType_t hpw = pdFALSE;
    if (s_te_sem != NULL) {
        xSemaphoreGiveFromISR(s_te_sem, &hpw);
    }
    if (hpw == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void send_cmd(uint8_t cmd)
{
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_io_handle, cmd, NULL, 0));
}

static void send_data(const uint8_t *data, size_t len)
{
    ESP_ERROR_CHECK(esp_lcd_panel_io_tx_param(s_io_handle, -1, data, len));
}

static void send_cmd_bytes(uint8_t cmd, const uint8_t *data, size_t len)
{
    send_cmd(cmd);
    if (len > 0 && data != NULL) {
        send_data(data, len);
    }
}

static void hw_reset(void)
{
    gpio_set_level(RLCD_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(RLCD_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(RLCD_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

static void st7305_init_sequence(void)
{
    hw_reset();

    static const uint8_t d6[] = {0x17, 0x02};
    static const uint8_t d1[] = {0x01};
    static const uint8_t c0[] = {0x11, 0x04};
    static const uint8_t c1[] = {0x69, 0x69, 0x69, 0x69};
    static const uint8_t c2[] = {0x19, 0x19, 0x19, 0x19};
    static const uint8_t c4[] = {0x4B, 0x4B, 0x4B, 0x4B};
    static const uint8_t c5[] = {0x19, 0x19, 0x19, 0x19};
    static const uint8_t d8[] = {0x80, 0xE9};
    static const uint8_t b2[] = {0x02};
    static const uint8_t b3[] = {0xE5, 0xF6, 0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
    static const uint8_t b4[] = {0x05, 0x46, 0x77, 0x77, 0x77, 0x77, 0x76, 0x45};
    static const uint8_t r62[] = {0x32, 0x03, 0x1F};
    static const uint8_t b7[] = {0x13};
    static const uint8_t b0[] = {0x64};
    static const uint8_t c9[] = {0x00};
    static const uint8_t r36[] = {0x48};
    static const uint8_t r3a[] = {0x11};
    static const uint8_t b9[] = {0x20};
    static const uint8_t b8[] = {0x29};
    static const uint8_t r2a[] = {0x12, 0x2A};
    static const uint8_t r2b[] = {0x00, 0xC7};
    static const uint8_t r35[] = {0x00};
    static const uint8_t d0[] = {0xFF};

    send_cmd_bytes(0xD6, d6, sizeof(d6));
    send_cmd_bytes(0xD1, d1, sizeof(d1));
    send_cmd_bytes(0xC0, c0, sizeof(c0));
    send_cmd_bytes(0xC1, c1, sizeof(c1));
    send_cmd_bytes(0xC2, c2, sizeof(c2));
    send_cmd_bytes(0xC4, c4, sizeof(c4));
    send_cmd_bytes(0xC5, c5, sizeof(c5));
    send_cmd_bytes(0xD8, d8, sizeof(d8));
    send_cmd_bytes(0xB2, b2, sizeof(b2));
    send_cmd_bytes(0xB3, b3, sizeof(b3));
    send_cmd_bytes(0xB4, b4, sizeof(b4));
    send_cmd_bytes(0x62, r62, sizeof(r62));
    send_cmd_bytes(0xB7, b7, sizeof(b7));
    send_cmd_bytes(0xB0, b0, sizeof(b0));

    send_cmd(0x11); /* Sleep Out */
    vTaskDelay(pdMS_TO_TICKS(200));

    send_cmd_bytes(0xC9, c9, sizeof(c9));
    send_cmd_bytes(0x36, r36, sizeof(r36));
    send_cmd_bytes(0x3A, r3a, sizeof(r3a));
    send_cmd_bytes(0xB9, b9, sizeof(b9));
    send_cmd_bytes(0xB8, b8, sizeof(b8));
    send_cmd(0x21); /* Inversion On */
    send_cmd_bytes(0x2A, r2a, sizeof(r2a));
    send_cmd_bytes(0x2B, r2b, sizeof(r2b));
    send_cmd_bytes(0x35, r35, sizeof(r35));
    send_cmd_bytes(0xD0, d0, sizeof(d0));
    send_cmd(0x38); /* High Power / Normal Mode */
    send_cmd(0x29); /* Display On */
}

esp_err_t rlcd_init(rlcd_rotation_t initial_rotation)
{
    if (s_fb != NULL) {
        rlcd_set_rotation(initial_rotation);
        return ESP_OK;
    }

    spi_bus_config_t buscfg = {
        .mosi_io_num = RLCD_PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = RLCD_PIN_SCK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = RLCD_BUFFER_BYTES + 16,
    };
    esp_err_t err = spi_bus_initialize(RLCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return err;
    }

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = RLCD_PIN_CS,
        .dc_gpio_num = RLCD_PIN_DC,
        .spi_mode = 0,
        .pclk_hz = RLCD_SPI_CLOCK_HZ,
        .trans_queue_depth = 10,
        .on_color_trans_done = on_color_trans_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    err = esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)RLCD_SPI_HOST, &io_cfg, &s_io_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_lcd_new_panel_io_spi failed: %s", esp_err_to_name(err));
        return err;
    }

    gpio_config_t rst_cfg = {
        .pin_bit_mask = (1ULL << RLCD_PIN_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&rst_cfg));
    gpio_set_level(RLCD_PIN_RST, 1);

    s_dma_done_sem = xSemaphoreCreateBinary();
    s_te_sem = xSemaphoreCreateBinary();
    if (s_dma_done_sem == NULL || s_te_sem == NULL) {
        ESP_LOGE(TAG, "Failed to create RLCD sync semaphores");
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(s_dma_done_sem);

    /* Allocate double-buffered 15 KB framebuffers in DMA-capable internal SRAM */
    s_fbs[0] = (uint8_t *)heap_caps_malloc(RLCD_BUFFER_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (s_fbs[0] == NULL) {
        ESP_LOGE(TAG, "Failed to allocate %d-byte framebuffer", RLCD_BUFFER_BYTES);
        return ESP_ERR_NO_MEM;
    }
    s_fbs[1] = (uint8_t *)heap_caps_malloc(RLCD_BUFFER_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (s_fbs[1] == NULL) {
        ESP_LOGW(TAG, "Second framebuffer alloc failed; falling back to sync single-buffer");
    } else {
        memset(s_fbs[1], 0xFF, RLCD_BUFFER_BYTES);
    }
    s_draw_idx = 0;
    s_screen_fb = s_fbs[0];
    s_fb = s_target_canvas && s_canvas_fb ? s_canvas_fb : s_screen_fb;

    rlcd_fonts_init();
    rlcd_set_rotation(initial_rotation);
    st7305_init_sequence();

    gpio_config_t te_cfg = {
        .pin_bit_mask = (1ULL << RLCD_PIN_TE),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_POSEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&te_cfg));
    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err == ESP_OK || isr_err == ESP_ERR_INVALID_STATE) {
        if (gpio_isr_handler_add(RLCD_PIN_TE, te_gpio_isr, NULL) == ESP_OK) {
            xSemaphoreTake(s_te_sem, 0);
            if (xSemaphoreTake(s_te_sem, pdMS_TO_TICKS(80)) == pdTRUE) {
                s_te_enabled = true;
            } else {
                ESP_LOGW(TAG, "TE signal on GPIO%d not detected; flushing without VSYNC", RLCD_PIN_TE);
            }
        }
    }

    rlcd_clear(false);
    err = rlcd_flush();

    ESP_LOGI(TAG, "ST7305 RLCD initialized (%ux%u, %s, %s, TE=%s)",
             s_width, s_height,
             s_rotation == RLCD_ROTATION_LANDSCAPE ? "landscape" : "portrait",
             s_fbs[1] ? "double-buf" : "single-buf",
             s_te_enabled ? "on" : "off");
    return err;
}

void rlcd_set_rotation(rlcd_rotation_t rotation)
{
    if (s_rotation != rotation && s_canvas_fb != NULL) {
        memset(s_canvas_fb, 0xFF, RLCD_BUFFER_BYTES);
    }
    s_rotation = rotation;
    if (rotation == RLCD_ROTATION_LANDSCAPE) {
        s_width = 400;
        s_height = 300;
    } else {
        s_width = 300;
        s_height = 400;
    }
}

rlcd_rotation_t rlcd_get_rotation(void)
{
    return s_rotation;
}

uint16_t rlcd_width(void)
{
    return s_width;
}

uint16_t rlcd_height(void)
{
    return s_height;
}

void rlcd_clear(bool black)
{
    if (s_fb == NULL) {
        return;
    }
    /* ST7305 polarity: bit 1 = White (0xFF), bit 0 = Black (0x00) */
    memset(s_fb, black ? 0x00 : 0xFF, RLCD_BUFFER_BYTES);
}

static inline void set_pixel_unchecked(uint16_t x, uint16_t y, bool black)
{
    uint32_t index;
    uint8_t bit;

    if (s_rotation == RLCD_ROTATION_LANDSCAPE) {
        uint16_t inv_y = (uint16_t)(s_height - 1 - y);
        uint16_t byte_x = x >> 1;
        uint16_t block_y = inv_y >> 2;
        index = (uint32_t)byte_x * (s_height >> 2) + block_y;
        uint8_t local_x = x & 0x01;
        uint8_t local_y = inv_y & 0x03;
        bit = 7 - ((local_y << 1) | local_x);
    } else {
        uint16_t byte_x = x >> 2;
        uint16_t byte_y = y >> 1;
        index = (uint32_t)byte_y * (s_width >> 2) + byte_x;
        uint8_t local_x = x & 0x03;
        uint8_t local_y = y & 0x01;
        bit = 7 - ((local_x << 1) | local_y);
    }

    uint8_t mask = (uint8_t)(1U << bit);
    if (black) {
        s_fb[index] &= (uint8_t)~mask;
    } else {
        s_fb[index] |= mask;
    }
}

void rlcd_set_pixel(int16_t x, int16_t y, bool black)
{
    if (s_fb == NULL || x < 0 || y < 0 || x >= (int16_t)s_width || y >= (int16_t)s_height) {
        return;
    }
    set_pixel_unchecked((uint16_t)x, (uint16_t)y, black);
}

void rlcd_fill_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool black)
{
    if (s_fb == NULL || w <= 0 || h <= 0) {
        return;
    }
    int16_t x0 = x < 0 ? 0 : x;
    int16_t y0 = y < 0 ? 0 : y;
    int16_t x1 = (x + w > (int16_t)s_width) ? (int16_t)s_width : (x + w);
    int16_t y1 = (y + h > (int16_t)s_height) ? (int16_t)s_height : (y + h);

    for (int16_t yy = y0; yy < y1; yy++) {
        for (int16_t xx = x0; xx < x1; xx++) {
            set_pixel_unchecked((uint16_t)xx, (uint16_t)yy, black);
        }
    }
}

void rlcd_draw_hline(int16_t x, int16_t y, int16_t w, bool black)
{
    rlcd_fill_rect(x, y, w, 1, black);
}

void rlcd_draw_vline(int16_t x, int16_t y, int16_t h, bool black)
{
    rlcd_fill_rect(x, y, 1, h, black);
}

void rlcd_draw_rect(int16_t x, int16_t y, int16_t w, int16_t h, bool black)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    rlcd_draw_hline(x, y, w, black);
    rlcd_draw_hline(x, y + h - 1, w, black);
    rlcd_draw_vline(x, y, h, black);
    rlcd_draw_vline(x + w - 1, y, h, black);
}

enum {
    CLIP_LEFT   = 1 << 0,
    CLIP_RIGHT  = 1 << 1,
    CLIP_BOTTOM = 1 << 2,
    CLIP_TOP    = 1 << 3,
};

static uint8_t clip_outcode(int32_t x, int32_t y, int32_t xmax, int32_t ymax)
{
    uint8_t code = 0;
    if (x < 0) code |= CLIP_LEFT;
    else if (x > xmax) code |= CLIP_RIGHT;
    if (y < 0) code |= CLIP_TOP;
    else if (y > ymax) code |= CLIP_BOTTOM;
    return code;
}

void rlcd_draw_line(int16_t x0, int16_t y0, int16_t x1, int16_t y1, bool black)
{
    if (s_fb == NULL) {
        return;
    }
    if (y0 == y1) {
        int16_t xmin = (x0 < x1) ? x0 : x1;
        int16_t w = (int16_t)(((x0 < x1) ? (x1 - x0) : (x0 - x1)) + 1);
        rlcd_draw_hline(xmin, y0, w, black);
        return;
    }
    if (x0 == x1) {
        int16_t ymin = (y0 < y1) ? y0 : y1;
        int16_t h = (int16_t)(((y0 < y1) ? (y1 - y0) : (y0 - y1)) + 1);
        rlcd_draw_vline(x0, ymin, h, black);
        return;
    }

    int32_t xmax = (int32_t)s_width - 1;
    int32_t ymax = (int32_t)s_height - 1;
    int32_t ax = x0, ay = y0, bx = x1, by = y1;
    uint8_t out0 = clip_outcode(ax, ay, xmax, ymax);
    uint8_t out1 = clip_outcode(bx, by, xmax, ymax);

    while (true) {
        if ((out0 | out1) == 0) {
            break;
        }
        if ((out0 & out1) != 0) {
            return;
        }
        uint8_t out = out0 ? out0 : out1;
        int32_t nx = 0, ny = 0;
        if (out & CLIP_BOTTOM) {
            nx = ax + (int32_t)(((int64_t)(bx - ax) * (ymax - ay)) / (by - ay));
            ny = ymax;
        } else if (out & CLIP_TOP) {
            nx = ax + (int32_t)(((int64_t)(bx - ax) * (0 - ay)) / (by - ay));
            ny = 0;
        } else if (out & CLIP_RIGHT) {
            ny = ay + (int32_t)(((int64_t)(by - ay) * (xmax - ax)) / (bx - ax));
            nx = xmax;
        } else {
            ny = ay + (int32_t)(((int64_t)(by - ay) * (0 - ax)) / (bx - ax));
            nx = 0;
        }
        if (out == out0) {
            ax = nx;
            ay = ny;
            out0 = clip_outcode(ax, ay, xmax, ymax);
        } else {
            bx = nx;
            by = ny;
            out1 = clip_outcode(bx, by, xmax, ymax);
        }
    }

    int32_t dx = (bx > ax) ? (bx - ax) : (ax - bx);
    int32_t sx = (ax < bx) ? 1 : -1;
    int32_t dy = -((by > ay) ? (by - ay) : (ay - by));
    int32_t sy = (ay < by) ? 1 : -1;
    int32_t err = dx + dy;

    while (true) {
        set_pixel_unchecked((uint16_t)ax, (uint16_t)ay, black);
        if (ax == bx && ay == by) {
            break;
        }
        int32_t e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            ax += sx;
        }
        if (e2 <= dx) {
            err += dx;
            ay += sy;
        }
    }
}

void rlcd_draw_circle(int16_t cx, int16_t cy, int16_t r, bool black)
{
    if (s_fb == NULL || r < 0) {
        return;
    }
    if (r == 0) {
        rlcd_set_pixel(cx, cy, black);
        return;
    }
    int32_t x = r;
    int32_t y = 0;
    int32_t err = 1 - x;

    while (x >= y) {
        rlcd_set_pixel((int16_t)(cx + x), (int16_t)(cy + y), black);
        rlcd_set_pixel((int16_t)(cx + y), (int16_t)(cy + x), black);
        rlcd_set_pixel((int16_t)(cx - y), (int16_t)(cy + x), black);
        rlcd_set_pixel((int16_t)(cx - x), (int16_t)(cy + y), black);
        rlcd_set_pixel((int16_t)(cx - x), (int16_t)(cy - y), black);
        rlcd_set_pixel((int16_t)(cx - y), (int16_t)(cy - x), black);
        rlcd_set_pixel((int16_t)(cx + y), (int16_t)(cy - x), black);
        rlcd_set_pixel((int16_t)(cx + x), (int16_t)(cy - y), black);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

void rlcd_fill_circle(int16_t cx, int16_t cy, int16_t r, bool black)
{
    if (s_fb == NULL || r < 0) {
        return;
    }
    if (r == 0) {
        rlcd_set_pixel(cx, cy, black);
        return;
    }
    int32_t x = r;
    int32_t y = 0;
    int32_t err = 1 - x;

    while (x >= y) {
        rlcd_draw_hline((int16_t)(cx - x), (int16_t)(cy + y), (int16_t)(2 * x + 1), black);
        rlcd_draw_hline((int16_t)(cx - x), (int16_t)(cy - y), (int16_t)(2 * x + 1), black);
        rlcd_draw_hline((int16_t)(cx - y), (int16_t)(cy + x), (int16_t)(2 * y + 1), black);
        rlcd_draw_hline((int16_t)(cx - y), (int16_t)(cy - x), (int16_t)(2 * y + 1), black);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

int rlcd_draw_text(const rlcd_font_t *font, int16_t x, int16_t y, const char *text, bool black)
{
    if (s_fb == NULL || text == NULL) {
        return 0;
    }
    if (font == NULL) {
        font = rlcd_font_default();
    }

    int cursor_x = x;
    const unsigned char *p = (const unsigned char *)text;
    while (*p != '\0') {
        uint8_t ch = *p++;
        if (ch == '\t') {
            cursor_x += rlcd_font_get_glyph(font, ' ')->x_advance * 4;
            continue;
        }
        const rlcd_glyph_t *g = rlcd_font_get_glyph(font, ch);
        if (g->width > 0 && g->height > 0) {
            uint16_t row_bytes = (uint16_t)((g->width + 7) / 8);
            const uint8_t *bmp = font->bitmap + g->data_offset;
            int16_t gx0 = (int16_t)(cursor_x + g->x_offset);
            int16_t gy0 = (int16_t)(y + g->y_offset);

            for (uint8_t row = 0; row < g->height; row++) {
                int16_t py = gy0 + row;
                if (py < 0 || py >= (int16_t)s_height) {
                    continue;
                }
                const uint8_t *row_ptr = bmp + (size_t)row * row_bytes;
                for (uint8_t col = 0; col < g->width; col++) {
                    uint8_t byte_val = row_ptr[col >> 3];
                    if (byte_val & (1U << (7 - (col & 7)))) {
                        int16_t px = gx0 + col;
                        if (px >= 0 && px < (int16_t)s_width) {
                            set_pixel_unchecked((uint16_t)px, (uint16_t)py, black);
                        }
                    }
                }
            }
        }
        cursor_x += g->x_advance;
    }

    return cursor_x - x;
}

static esp_err_t ensure_canvas_allocated(void)
{
    if (s_canvas_fb != NULL) {
        return ESP_OK;
    }
    s_canvas_fb = (uint8_t *)heap_caps_malloc(RLCD_BUFFER_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_canvas_fb == NULL) {
        s_canvas_fb = (uint8_t *)heap_caps_malloc(RLCD_BUFFER_BYTES, MALLOC_CAP_8BIT);
    }
    if (s_canvas_fb == NULL) {
        ESP_LOGE(TAG, "Failed to allocate %d-byte offscreen canvas", RLCD_BUFFER_BYTES);
        return ESP_ERR_NO_MEM;
    }
    memset(s_canvas_fb, 0xFF, RLCD_BUFFER_BYTES);
    return ESP_OK;
}

esp_err_t rlcd_set_target_canvas(bool use_canvas)
{
    if (s_screen_fb == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (use_canvas) {
        esp_err_t err = ensure_canvas_allocated();
        if (err != ESP_OK) {
            return err;
        }
        s_target_canvas = true;
        s_fb = s_canvas_fb;
    } else {
        s_target_canvas = false;
        s_fb = s_screen_fb;
    }
    return ESP_OK;
}

bool rlcd_get_target_canvas(void)
{
    return s_target_canvas;
}

esp_err_t rlcd_canvas_blit(void)
{
    if (s_screen_fb == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ensure_canvas_allocated();
    if (err != ESP_OK) {
        return err;
    }
    memcpy(s_screen_fb, s_canvas_fb, RLCD_BUFFER_BYTES);
    return ESP_OK;
}

esp_err_t rlcd_flush(void)
{
    if (s_io_handle == NULL || s_screen_fb == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    /* Ensure any previous SPI DMA transfer has completed before swapping buffers */
    if (s_dma_done_sem != NULL) {
        xSemaphoreTake(s_dma_done_sem, portMAX_DELAY);
    }

    /* Align GRAM write to ST7305 vertical blanking edge when TE is active */
    if (s_te_enabled && s_te_sem != NULL) {
        xSemaphoreTake(s_te_sem, 0);
        xSemaphoreTake(s_te_sem, pdMS_TO_TICKS(35));
    }

    const uint8_t *tx_buf = s_screen_fb;
    static const uint8_t r2a[] = {0x12, 0x2A};
    static const uint8_t r2b[] = {0x00, 0xC7};
    send_cmd_bytes(0x2A, r2a, sizeof(r2a));
    send_cmd_bytes(0x2B, r2b, sizeof(r2b));
    send_cmd(0x2C);

    esp_err_t err = esp_lcd_panel_io_tx_color(s_io_handle, -1, tx_buf, RLCD_BUFFER_BYTES);
    if (err != ESP_OK) {
        if (s_dma_done_sem != NULL) {
            xSemaphoreGive(s_dma_done_sem);
        }
        return err;
    }

    if (s_fbs[1] != NULL) {
        s_draw_idx ^= 1U;
        s_screen_fb = s_fbs[s_draw_idx];
        memcpy(s_screen_fb, tx_buf, RLCD_BUFFER_BYTES);
        if (!s_target_canvas) {
            s_fb = s_screen_fb;
        }
    } else if (s_dma_done_sem != NULL) {
        /* Single-buffer fallback: wait for DMA so subsequent draws cannot overwrite tx_buf */
        xSemaphoreTake(s_dma_done_sem, portMAX_DELAY);
        xSemaphoreGive(s_dma_done_sem);
    }

    return ESP_OK;
}
