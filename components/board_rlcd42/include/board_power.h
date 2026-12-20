#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOARD_BTN_KEY = 0,
    BOARD_BTN_BOOT = 1,
    BOARD_BTN_KEY_BOOT = 2,
} board_btn_id_t;

typedef struct {
    board_btn_id_t id;
    bool long_press;
} board_btn_event_t;

typedef void (*board_btn_cb_t)(const board_btn_event_t *evt, void *ctx);

esp_err_t board_power_init(board_btn_cb_t btn_cb, void *cb_ctx);

/** Read battery voltage in volts and percentage (0..100). */
float board_battery_voltage(void);
uint8_t board_battery_percent(void);

#ifdef __cplusplus
}
#endif
