#include "lua_runtime.h"

#include <stdio.h>
#include <string.h>

#include "ble_hid_kbd.h"
#include "board_power.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#include "pcf85063_rtc.h"
#include "rlcd_font.h"
#include "st7305_rlcd.h"

static const char *TAG = "lua_bindings";

typedef enum {
    IN_EVT_BUTTON = 1,
    IN_EVT_KEY,
    IN_EVT_BLE_STATE,
} in_evt_type_t;

typedef struct {
    in_evt_type_t type;
    union {
        board_btn_event_t btn;
        ble_hid_key_event_t key;
        ble_hid_status_t ble;
    };
} lua_input_event_t;

static QueueHandle_t s_input_queue = NULL;
static const rlcd_font_t *s_active_font = NULL;
static volatile bool s_repl_exec_active = false;
static volatile bool s_repl_abort_req = false;

static void repl_abort_hook(lua_State *L, lua_Debug *ar)
{
    (void)ar;
    if (s_repl_abort_req) {
        s_repl_abort_req = false;
        luaL_error(L, "interrupted");
    }
}

const rlcd_font_t *lua_bindings_active_font(void)
{
    return s_active_font ? s_active_font : rlcd_font_default();
}

void lua_register_text_fs_modules(lua_State *L);

void lua_bindings_init_queue(void)
{
    if (s_input_queue == NULL) {
        s_input_queue = xQueueCreate(64, sizeof(lua_input_event_t));
    }
    if (s_active_font == NULL) {
        s_active_font = rlcd_font_default();
    }
}

void lua_runtime_push_button(const board_btn_event_t *evt)
{
    if (s_input_queue == NULL || evt == NULL) {
        return;
    }
    lua_input_event_t item = {.type = IN_EVT_BUTTON, .btn = *evt};
    xQueueSend(s_input_queue, &item, 0);
}

void lua_runtime_push_key(const ble_hid_key_event_t *evt)
{
    if (s_input_queue == NULL || evt == NULL) {
        return;
    }
    if (s_repl_exec_active && evt->pressed &&
        (evt->modifiers & (BLE_HID_MOD_LCTRL | BLE_HID_MOD_RCTRL)) != 0 &&
        evt->usage == 0x06) {
        s_repl_abort_req = true;
        return;
    }
    lua_input_event_t item = {.type = IN_EVT_KEY, .key = *evt};
    xQueueSend(s_input_queue, &item, 0);
}

void lua_runtime_push_ble_state(const ble_hid_status_t *status)
{
    if (s_input_queue == NULL || status == NULL) {
        return;
    }
    lua_input_event_t item = {.type = IN_EVT_BLE_STATE, .ble = *status};
    xQueueSend(s_input_queue, &item, 0);
}

/* ==================== display module ==================== */

static int l_display_width(lua_State *L)
{
    lua_pushinteger(L, rlcd_width());
    return 1;
}

static int l_display_height(lua_State *L)
{
    lua_pushinteger(L, rlcd_height());
    return 1;
}

static int l_display_rotation(lua_State *L)
{
    lua_pushstring(L, rlcd_get_rotation() == RLCD_ROTATION_LANDSCAPE ? "landscape" : "portrait");
    return 1;
}

static int l_display_set_rotation(lua_State *L)
{
    const char *rot = luaL_checkstring(L, 1);
    if (strcmp(rot, "landscape") == 0) {
        rlcd_set_rotation(RLCD_ROTATION_LANDSCAPE);
    } else if (strcmp(rot, "portrait") == 0) {
        rlcd_set_rotation(RLCD_ROTATION_PORTRAIT);
    } else {
        return luaL_error(L, "invalid rotation '%s' (expected 'landscape' or 'portrait')", rot);
    }
    return 0;
}

static int l_display_clear(lua_State *L)
{
    bool black = lua_toboolean(L, 1);
    rlcd_clear(black);
    return 0;
}

static int l_display_flush(lua_State *L)
{
    esp_err_t err = rlcd_flush();
    if (err != ESP_OK) {
        return luaL_error(L, "rlcd_flush failed: %s", esp_err_to_name(err));
    }
    return 0;
}

static int l_display_pixel(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    bool black = lua_isnone(L, 3) ? true : lua_toboolean(L, 3);
    rlcd_set_pixel((int16_t)x, (int16_t)y, black);
    return 0;
}

static int l_display_rect(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    int w = (int)luaL_checkinteger(L, 3);
    int h = (int)luaL_checkinteger(L, 4);
    bool black = lua_isnone(L, 5) ? true : lua_toboolean(L, 5);
    bool fill = lua_toboolean(L, 6);
    if (fill) {
        rlcd_fill_rect((int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, black);
    } else {
        rlcd_draw_rect((int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h, black);
    }
    return 0;
}

static int l_display_hline(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    int w = (int)luaL_checkinteger(L, 3);
    bool black = lua_isnone(L, 4) ? true : lua_toboolean(L, 4);
    rlcd_draw_hline((int16_t)x, (int16_t)y, (int16_t)w, black);
    return 0;
}

static int l_display_vline(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    int h = (int)luaL_checkinteger(L, 3);
    bool black = lua_isnone(L, 4) ? true : lua_toboolean(L, 4);
    rlcd_draw_vline((int16_t)x, (int16_t)y, (int16_t)h, black);
    return 0;
}

static int l_display_line(lua_State *L)
{
    int x0 = (int)luaL_checkinteger(L, 1);
    int y0 = (int)luaL_checkinteger(L, 2);
    int x1 = (int)luaL_checkinteger(L, 3);
    int y1 = (int)luaL_checkinteger(L, 4);
    bool black = lua_isnone(L, 5) ? true : lua_toboolean(L, 5);
    rlcd_draw_line((int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, black);
    return 0;
}

static int l_display_circle(lua_State *L)
{
    int cx = (int)luaL_checkinteger(L, 1);
    int cy = (int)luaL_checkinteger(L, 2);
    int r = (int)luaL_checkinteger(L, 3);
    bool black = lua_isnone(L, 4) ? true : lua_toboolean(L, 4);
    bool fill = lua_toboolean(L, 5);
    if (fill) {
        rlcd_fill_circle((int16_t)cx, (int16_t)cy, (int16_t)r, black);
    } else {
        rlcd_draw_circle((int16_t)cx, (int16_t)cy, (int16_t)r, black);
    }
    return 0;
}

static int l_display_target(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) {
        lua_pushstring(L, rlcd_get_target_canvas() ? "canvas" : "screen");
        return 1;
    }
    const char *tgt = luaL_checkstring(L, 1);
    bool use_canvas = false;
    if (strcmp(tgt, "canvas") == 0) {
        use_canvas = true;
    } else if (strcmp(tgt, "screen") != 0) {
        return luaL_error(L, "invalid target '%s' (expected 'screen' or 'canvas')", tgt);
    }
    esp_err_t err = rlcd_set_target_canvas(use_canvas);
    if (err != ESP_OK) {
        return luaL_error(L, "display.target failed: %s", esp_err_to_name(err));
    }
    return 0;
}

static int l_display_canvas_blit(lua_State *L)
{
    esp_err_t err = rlcd_canvas_blit();
    if (err != ESP_OK) {
        return luaL_error(L, "display.canvas_blit failed: %s", esp_err_to_name(err));
    }
    return 0;
}

static int l_display_text(lua_State *L)
{
    int x = (int)luaL_checkinteger(L, 1);
    int y = (int)luaL_checkinteger(L, 2);
    const char *text = luaL_checkstring(L, 3);
    bool black = lua_isnone(L, 4) ? true : lua_toboolean(L, 4);
    int adv = rlcd_draw_text(s_active_font, (int16_t)x, (int16_t)y, text, black);
    lua_pushinteger(L, adv);
    return 1;
}

static int l_display_measure(lua_State *L)
{
    const char *text = luaL_checkstring(L, 1);
    const rlcd_font_t *f = s_active_font ? s_active_font : rlcd_font_default();
    lua_pushinteger(L, rlcd_font_measure_text(f, text));
    lua_pushinteger(L, f ? f->line_height : 16);
    return 2;
}

static int l_display_font(lua_State *L)
{
    const rlcd_font_t *f = s_active_font ? s_active_font : rlcd_font_default();
    if (f == NULL) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, f->name);
    lua_pushstring(L, f->display_name);
    lua_pushinteger(L, f->line_height);
    return 3;
}

static int l_display_set_font(lua_State *L)
{
    const char *name = luaL_checkstring(L, 1);
    const rlcd_font_t *f = rlcd_font_find(name);
    if (f == NULL) {
        lua_pushboolean(L, 0);
        lua_pushfstring(L, "unknown font '%s'", name);
        return 2;
    }
    s_active_font = f;
    lua_pushboolean(L, 1);
    return 1;
}

static int l_display_list_fonts(lua_State *L)
{
    size_t count = rlcd_font_count();
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; i++) {
        const rlcd_font_t *f = rlcd_font_at(i);
        lua_createtable(L, 0, 4);
        lua_pushstring(L, f->name);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, f->display_name);
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, f->line_height);
        lua_setfield(L, -2, "line_height");
        lua_pushboolean(L, f->monospace);
        lua_setfield(L, -2, "monospace");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    return 1;
}

static const luaL_Reg display_lib[] = {
    {"width", l_display_width},
    {"height", l_display_height},
    {"rotation", l_display_rotation},
    {"set_rotation", l_display_set_rotation},
    {"clear", l_display_clear},
    {"flush", l_display_flush},
    {"pixel", l_display_pixel},
    {"rect", l_display_rect},
    {"hline", l_display_hline},
    {"vline", l_display_vline},
    {"line", l_display_line},
    {"circle", l_display_circle},
    {"target", l_display_target},
    {"canvas_blit", l_display_canvas_blit},
    {"text", l_display_text},
    {"measure", l_display_measure},
    {"font", l_display_font},
    {"set_font", l_display_set_font},
    {"list_fonts", l_display_list_fonts},
    {NULL, NULL},
};

/* ==================== rtc module ==================== */

static int l_rtc_get(lua_State *L)
{
    rtc_datetime_t dt = {0};
    if (pcf85063_get_datetime(&dt) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, dt.year);    lua_setfield(L, -2, "year");
    lua_pushinteger(L, dt.month);   lua_setfield(L, -2, "month");
    lua_pushinteger(L, dt.day);     lua_setfield(L, -2, "day");
    lua_pushinteger(L, dt.hour);    lua_setfield(L, -2, "hour");
    lua_pushinteger(L, dt.minute);  lua_setfield(L, -2, "min");
    lua_pushinteger(L, dt.second);  lua_setfield(L, -2, "sec");
    lua_pushinteger(L, dt.weekday); lua_setfield(L, -2, "weekday");
    lua_pushboolean(L, dt.valid);   lua_setfield(L, -2, "valid");
    return 1;
}

static int l_rtc_set(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TTABLE);
    rtc_datetime_t dt = {0};
    lua_getfield(L, 1, "year");    dt.year = (uint16_t)luaL_checkinteger(L, -1); lua_pop(L, 1);
    lua_getfield(L, 1, "month");   dt.month = (uint8_t)luaL_checkinteger(L, -1); lua_pop(L, 1);
    lua_getfield(L, 1, "day");     dt.day = (uint8_t)luaL_checkinteger(L, -1); lua_pop(L, 1);
    lua_getfield(L, 1, "hour");    dt.hour = (uint8_t)luaL_checkinteger(L, -1); lua_pop(L, 1);
    lua_getfield(L, 1, "min");     dt.minute = (uint8_t)luaL_checkinteger(L, -1); lua_pop(L, 1);
    lua_getfield(L, 1, "sec");     dt.second = (uint8_t)luaL_optinteger(L, -1, 0); lua_pop(L, 1);
    lua_getfield(L, 1, "weekday"); dt.weekday = (uint8_t)luaL_optinteger(L, -1, 0); lua_pop(L, 1);

    esp_err_t err = pcf85063_set_datetime(&dt);
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static int l_rtc_iso(lua_State *L)
{
    rtc_datetime_t dt = {0};
    if (pcf85063_get_datetime(&dt) != ESP_OK) {
        lua_pushstring(L, "rtc-unavailable");
        return 1;
    }
    char buf[32];
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u%s",
             dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second,
             dt.valid ? "" : "*");
    lua_pushstring(L, buf);
    return 1;
}

static const luaL_Reg rtc_lib[] = {
    {"get", l_rtc_get},
    {"set", l_rtc_set},
    {"iso", l_rtc_iso},
    {NULL, NULL},
};

/* ==================== sys module ==================== */

static int l_sys_battery(lua_State *L)
{
    lua_pushnumber(L, (lua_Number)board_battery_voltage());
    lua_pushinteger(L, board_battery_percent());
    return 2;
}

static int l_sys_uptime_ms(lua_State *L)
{
    lua_pushinteger(L, (lua_Integer)(esp_timer_get_time() / 1000LL));
    return 1;
}

static int l_sys_free_mem(lua_State *L)
{
    lua_createtable(L, 0, 2);
    lua_pushinteger(L, (lua_Integer)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    lua_setfield(L, -2, "internal");
    lua_pushinteger(L, (lua_Integer)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    lua_setfield(L, -2, "psram");
    return 1;
}

static int l_sys_sleep_ms(lua_State *L)
{
    lua_Integer ms = luaL_checkinteger(L, 1);
    if (ms > 0) {
        if (!s_repl_exec_active) {
            vTaskDelay(pdMS_TO_TICKS((uint32_t)ms));
        } else {
            lua_Integer rem = ms;
            while (rem > 0) {
                if (s_repl_abort_req) {
                    s_repl_abort_req = false;
                    return luaL_error(L, "interrupted");
                }
                lua_Integer chunk = (rem > 20) ? 20 : rem;
                vTaskDelay(pdMS_TO_TICKS((uint32_t)chunk));
                rem -= chunk;
            }
        }
    }
    return 0;
}

static int l_sys_repl_exec(lua_State *L)
{
    bool active = lua_toboolean(L, 1);
    if (active) {
        s_repl_abort_req = false;
        s_repl_exec_active = true;
        lua_sethook(L, repl_abort_hook, LUA_MASKCOUNT, 4096);
    } else {
        s_repl_exec_active = false;
        s_repl_abort_req = false;
        lua_sethook(L, NULL, 0, 0);
    }
    return 0;
}

static int l_sys_log(lua_State *L)
{
    const char *msg = luaL_checkstring(L, 1);
    ESP_LOGI(TAG, "[lua] %s", msg);
    return 0;
}

static const luaL_Reg sys_lib[] = {
    {"battery", l_sys_battery},
    {"uptime_ms", l_sys_uptime_ms},
    {"free_mem", l_sys_free_mem},
    {"sleep_ms", l_sys_sleep_ms},
    {"repl_exec", l_sys_repl_exec},
    {"log", l_sys_log},
    {NULL, NULL},
};

/* ==================== input module ==================== */

static int l_input_poll(lua_State *L)
{
    if (s_input_queue == NULL) {
        lua_pushnil(L);
        return 1;
    }

    lua_Integer timeout_ms = luaL_optinteger(L, 1, 0);
    TickType_t ticks = (timeout_ms < 0) ? portMAX_DELAY : pdMS_TO_TICKS((uint32_t)timeout_ms);

    lua_input_event_t evt;
    if (xQueueReceive(s_input_queue, &evt, ticks) != pdTRUE) {
        lua_pushnil(L);
        return 1;
    }

    if (evt.type == IN_EVT_BUTTON) {
        const char *btn_name = "key";
        if (evt.btn.id == BOARD_BTN_BOOT) {
            btn_name = "boot";
        } else if (evt.btn.id == BOARD_BTN_KEY_BOOT) {
            btn_name = "key_boot";
        }
        lua_createtable(L, 0, 3);
        lua_pushstring(L, "button");
        lua_setfield(L, -2, "type");
        lua_pushstring(L, btn_name);
        lua_setfield(L, -2, "button");
        lua_pushboolean(L, evt.btn.long_press);
        lua_setfield(L, -2, "long_press");
        return 1;
    }

    if (evt.type == IN_EVT_KEY) {
        lua_createtable(L, 0, 8);
        lua_pushstring(L, "key");
        lua_setfield(L, -2, "type");
        lua_pushstring(L, evt.key.name ? evt.key.name : "Unknown");
        lua_setfield(L, -2, "key");
        if (evt.key.ascii >= 0x20 && evt.key.ascii <= 0x7E) {
            char s[2] = {evt.key.ascii, '\0'};
            lua_pushstring(L, s);
        } else {
            lua_pushnil(L);
        }
        lua_setfield(L, -2, "char");
        lua_pushinteger(L, evt.key.usage);
        lua_setfield(L, -2, "code");
        lua_pushboolean(L, evt.key.pressed);
        lua_setfield(L, -2, "pressed");
        lua_pushboolean(L, (evt.key.modifiers & (BLE_HID_MOD_LCTRL | BLE_HID_MOD_RCTRL)) != 0);
        lua_setfield(L, -2, "ctrl");
        lua_pushboolean(L, (evt.key.modifiers & (BLE_HID_MOD_LSHIFT | BLE_HID_MOD_RSHIFT)) != 0);
        lua_setfield(L, -2, "shift");
        lua_pushboolean(L, (evt.key.modifiers & (BLE_HID_MOD_LALT | BLE_HID_MOD_RALT)) != 0);
        lua_setfield(L, -2, "alt");
        return 1;
    }

    if (evt.type == IN_EVT_BLE_STATE) {
        const char *state_str = "idle";
        switch (evt.ble.state) {
        case BLE_HID_STATE_SCANNING:     state_str = "scanning"; break;
        case BLE_HID_STATE_CONNECTING:   state_str = "connecting"; break;
        case BLE_HID_STATE_CONNECTED:    state_str = "connected"; break;
        case BLE_HID_STATE_DISCONNECTED: state_str = "disconnected"; break;
        default: break;
        }
        lua_createtable(L, 0, 4);
        lua_pushstring(L, "ble");
        lua_setfield(L, -2, "type");
        lua_pushstring(L, state_str);
        lua_setfield(L, -2, "state");
        lua_pushstring(L, evt.ble.device_name);
        lua_setfield(L, -2, "name");
        lua_pushstring(L, evt.ble.device_addr);
        lua_setfield(L, -2, "addr");
        return 1;
    }

    lua_pushnil(L);
    return 1;
}

static const luaL_Reg input_lib[] = {
    {"poll", l_input_poll},
    {NULL, NULL},
};

/* ==================== ble module ==================== */

static int l_ble_scan(lua_State *L)
{
    uint32_t sec = (uint32_t)luaL_optinteger(L, 1, 5);
    esp_err_t err = ble_hid_start_scan(sec);
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static int l_ble_forget(lua_State *L)
{
    esp_err_t err = ble_hid_forget_bonds();
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static int l_ble_status(lua_State *L)
{
    ble_hid_status_t st;
    ble_hid_get_status(&st);
    const char *state_str = "idle";
    switch (st.state) {
    case BLE_HID_STATE_SCANNING:     state_str = "scanning"; break;
    case BLE_HID_STATE_CONNECTING:   state_str = "connecting"; break;
    case BLE_HID_STATE_CONNECTED:    state_str = "connected"; break;
    case BLE_HID_STATE_DISCONNECTED: state_str = "disconnected"; break;
    default: break;
    }
    lua_createtable(L, 0, 4);
    lua_pushstring(L, state_str);
    lua_setfield(L, -2, "state");
    lua_pushboolean(L, st.state == BLE_HID_STATE_CONNECTED);
    lua_setfield(L, -2, "connected");
    lua_pushstring(L, st.device_name);
    lua_setfield(L, -2, "name");
    lua_pushstring(L, st.device_addr);
    lua_setfield(L, -2, "addr");
    return 1;
}

static const luaL_Reg ble_lib[] = {
    {"scan", l_ble_scan},
    {"forget", l_ble_forget},
    {"status", l_ble_status},
    {NULL, NULL},
};

void lua_register_board_modules(lua_State *L)
{
    luaL_newlib(L, display_lib); lua_setglobal(L, "display");
    luaL_newlib(L, rtc_lib);     lua_setglobal(L, "rtc");
    luaL_newlib(L, sys_lib);     lua_setglobal(L, "sys");
    luaL_newlib(L, input_lib);   lua_setglobal(L, "input");
    luaL_newlib(L, ble_lib);     lua_setglobal(L, "ble");
    lua_register_text_fs_modules(L);
}
