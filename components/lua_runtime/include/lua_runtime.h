#pragma once

#include <stddef.h>

#include "ble_hid_kbd.h"
#include "board_power.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Initialize the Lua 5.4 VM (PSRAM-backed) and register all hardware bindings. */
esp_err_t lua_runtime_init(void);

/** Push a hardware button event into Lua's input queue. */
void lua_runtime_push_button(const board_btn_event_t *evt);

/** Push a BLE HID keyboard event into Lua's input queue. */
void lua_runtime_push_key(const ble_hid_key_event_t *evt);

/** Push a BLE HID connection state update into Lua's input queue. */
void lua_runtime_push_ble_state(const ble_hid_status_t *status);

/** Run a Lua script buffer (returns ESP_OK on clean exit, ESP_FAIL on Lua error). */
esp_err_t lua_runtime_exec_buffer(const char *code, size_t len, const char *chunk_name);

#ifdef __cplusplus
}
#endif
