#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_HID_MOD_LCTRL   (1U << 0)
#define BLE_HID_MOD_LSHIFT  (1U << 1)
#define BLE_HID_MOD_LALT    (1U << 2)
#define BLE_HID_MOD_LGUI    (1U << 3)
#define BLE_HID_MOD_RCTRL   (1U << 4)
#define BLE_HID_MOD_RSHIFT  (1U << 5)
#define BLE_HID_MOD_RALT    (1U << 6)
#define BLE_HID_MOD_RGUI    (1U << 7)

typedef struct {
    uint8_t usage;       /* USB HID Usage Page 0x07 keycode */
    uint8_t modifiers;   /* Bitmask of BLE_HID_MOD_* */
    bool pressed;        /* true = down, false = up */
    char ascii;          /* Printable ASCII or '\n', '\b', '\t', '\x1b', or 0 */
    const char *name;    /* Key name, e.g. "a", "Enter", "Up", "Backspace" */
} ble_hid_key_event_t;

typedef enum {
    BLE_HID_STATE_IDLE = 0,
    BLE_HID_STATE_SCANNING,
    BLE_HID_STATE_CONNECTING,
    BLE_HID_STATE_CONNECTED,
    BLE_HID_STATE_DISCONNECTED,
} ble_hid_state_t;

typedef struct {
    ble_hid_state_t state;
    char device_name[64];
    char device_addr[20];
} ble_hid_status_t;

typedef void (*ble_hid_key_cb_t)(const ble_hid_key_event_t *evt, void *ctx);
typedef void (*ble_hid_state_cb_t)(const ble_hid_status_t *status, void *ctx);

esp_err_t ble_hid_init(ble_hid_key_cb_t key_cb, ble_hid_state_cb_t state_cb, void *cb_ctx);

/** Trigger an async scan for BLE HID keyboards and connect to the best match. */
esp_err_t ble_hid_start_scan(uint32_t duration_sec);

/** Disconnect current keyboard and clear all bonded HID peers from NVS. */
esp_err_t ble_hid_forget_bonds(void);

/** Get current BLE HID connection/scan status. */
void ble_hid_get_status(ble_hid_status_t *out);

/** Internal helper: translate HID usage + modifier mask to key event fields. */
void ble_hid_translate_usage(uint8_t usage, uint8_t modifiers, bool pressed, ble_hid_key_event_t *out);

#ifdef __cplusplus
}
#endif
