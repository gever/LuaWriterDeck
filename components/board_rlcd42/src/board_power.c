#include "board_power.h"

#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_power";

static adc_oneshot_unit_handle_t s_adc = NULL;
static adc_cali_handle_t s_cali = NULL;
static bool s_cali_enabled = false;
static board_btn_cb_t s_btn_cb = NULL;
static void *s_btn_ctx = NULL;

typedef struct {
    gpio_num_t pin;
    board_btn_id_t id;
    bool was_down;
    bool long_fired;
    bool chord_suppressed;
    uint32_t down_ticks;
} btn_state_t;

static void button_poll_task(void *arg)
{
    btn_state_t btns[2] = {
        {.pin = BOARD_PIN_KEY_BTN, .id = BOARD_BTN_KEY},
        {.pin = BOARD_PIN_BOOT_BTN, .id = BOARD_BTN_BOOT},
    };
    const TickType_t poll_ms = 25;
    const uint32_t long_press_ticks = pdMS_TO_TICKS(700);
    const uint32_t chord_ticks = pdMS_TO_TICKS(80);
    bool chord_active = false;
    bool chord_fired = false;
    uint32_t both_down_ticks = 0;

    while (true) {
        TickType_t now = xTaskGetTickCount();
        bool key_down = (gpio_get_level(btns[0].pin) == 0);
        bool boot_down = (gpio_get_level(btns[1].pin) == 0);

        if (key_down && boot_down) {
            if (!chord_active) {
                chord_active = true;
                chord_fired = false;
                both_down_ticks = now;
            } else if (!chord_fired && (now - both_down_ticks) >= chord_ticks) {
                chord_fired = true;
                btns[0].chord_suppressed = true;
                btns[1].chord_suppressed = true;
                if (s_btn_cb != NULL) {
                    board_btn_event_t evt = {.id = BOARD_BTN_KEY_BOOT, .long_press = false};
                    s_btn_cb(&evt, s_btn_ctx);
                }
            }
        } else if (!key_down && !boot_down) {
            chord_active = false;
            chord_fired = false;
        }

        for (size_t i = 0; i < 2; i++) {
            bool down = (i == 0) ? key_down : boot_down;
            if (down && !btns[i].was_down) {
                btns[i].was_down = true;
                btns[i].long_fired = false;
                btns[i].down_ticks = now;
            } else if (down && btns[i].was_down) {
                if (!btns[i].chord_suppressed && !chord_active &&
                    !btns[i].long_fired && (now - btns[i].down_ticks) >= long_press_ticks) {
                    btns[i].long_fired = true;
                    if (s_btn_cb != NULL) {
                        board_btn_event_t evt = {.id = btns[i].id, .long_press = true};
                        s_btn_cb(&evt, s_btn_ctx);
                    }
                }
            } else if (!down && btns[i].was_down) {
                if (!btns[i].chord_suppressed && !btns[i].long_fired &&
                    (now - btns[i].down_ticks) >= pdMS_TO_TICKS(30)) {
                    if (s_btn_cb != NULL) {
                        board_btn_event_t evt = {.id = btns[i].id, .long_press = false};
                        s_btn_cb(&evt, s_btn_ctx);
                    }
                }
                btns[i].was_down = false;
                btns[i].long_fired = false;
                btns[i].chord_suppressed = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
    }
}

esp_err_t board_power_init(board_btn_cb_t btn_cb, void *cb_ctx)
{
    s_btn_cb = btn_cb;
    s_btn_ctx = cb_ctx;

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = BOARD_BAT_ADC_UNIT,
    };
    esp_err_t err = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit failed: %s", esp_err_to_name(err));
        return err;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten = ADC_ATTEN_DB_12,
    };
    err = adc_oneshot_config_channel(s_adc, BOARD_BAT_ADC_CHAN, &chan_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_config_channel failed: %s", esp_err_to_name(err));
        return err;
    }

#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = BOARD_BAT_ADC_UNIT,
        .chan = BOARD_BAT_ADC_CHAN,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_cali) == ESP_OK) {
        s_cali_enabled = true;
    }
#endif

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << BOARD_PIN_KEY_BTN) | (1ULL << BOARD_PIN_BOOT_BTN),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_cfg));

    xTaskCreate(button_poll_task, "board_btn", 2560, NULL, 5, NULL);
    ESP_LOGI(TAG, "Battery ADC and buttons initialized (KEY=GPIO%d, BOOT=GPIO%d)",
             BOARD_PIN_KEY_BTN, BOARD_PIN_BOOT_BTN);
    return ESP_OK;
}

float board_battery_voltage(void)
{
    if (s_adc == NULL) {
        return 0.0f;
    }
    int raw = 0;
    if (adc_oneshot_read(s_adc, BOARD_BAT_ADC_CHAN, &raw) != ESP_OK) {
        return 0.0f;
    }
    int mv = 0;
    if (s_cali_enabled && adc_cali_raw_to_voltage(s_cali, raw, &mv) == ESP_OK) {
        return (mv * 0.001f) * BOARD_BAT_DIVIDER;
    }
    return ((raw / 4095.0f) * 3.3f) * BOARD_BAT_DIVIDER;
}

uint8_t board_battery_percent(void)
{
    float v = board_battery_voltage();
    if (v <= 3.0f) {
        return 0;
    }
    if (v >= 4.15f) {
        return 100;
    }
    return (uint8_t)(((v - 3.0f) / 1.15f) * 100.0f);
}
