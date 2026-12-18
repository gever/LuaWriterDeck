#include "pcf85063_rtc.h"

#include "board_i2c.h"
#include "board_pins.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

#define PCF85063_ADDR       0x51
#define PCF85063_REG_CTRL1  0x00
#define PCF85063_REG_SEC    0x04

static const char *TAG = "pcf85063_rtc";
static i2c_master_dev_handle_t s_dev = NULL;

static uint8_t bcd_to_bin(uint8_t val)
{
    return (uint8_t)((val & 0x0F) + ((val >> 4) * 10));
}

static uint8_t bin_to_bcd(uint8_t val)
{
    return (uint8_t)(((val / 10) << 4) | (val % 10));
}

esp_err_t pcf85063_init(void)
{
    if (s_dev != NULL) {
        return ESP_OK;
    }

    esp_err_t err = board_i2c_init();
    if (err != ESP_OK) {
        return err;
    }

    i2c_master_bus_handle_t bus = board_i2c_bus();
    err = i2c_master_probe(bus, PCF85063_ADDR, 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "PCF85063 not detected at 0x%02X: %s", PCF85063_ADDR, esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = PCF85063_ADDR,
        .scl_speed_hz = BOARD_I2C_FREQ_HZ,
    };
    err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Ensure 24-hour mode and clock running (clear STOP & 12_24 bits in CTRL1) */
    uint8_t ctrl1_reg = PCF85063_REG_CTRL1;
    uint8_t ctrl1 = 0;
    if (i2c_master_transmit_receive(s_dev, &ctrl1_reg, 1, &ctrl1, 1, 100) == ESP_OK) {
        uint8_t cleaned = (uint8_t)(ctrl1 & ~((1U << 5) | (1U << 1)));
        if (cleaned != ctrl1) {
            uint8_t cmd[2] = {PCF85063_REG_CTRL1, cleaned};
            i2c_master_transmit(s_dev, cmd, sizeof(cmd), 100);
        }
    }

    ESP_LOGI(TAG, "PCF85063 RTC initialized");
    return ESP_OK;
}

esp_err_t pcf85063_get_datetime(rtc_datetime_t *out)
{
    if (out == NULL || s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t reg = PCF85063_REG_SEC;
    uint8_t raw[7] = {0};
    esp_err_t err = i2c_master_transmit_receive(s_dev, &reg, 1, raw, sizeof(raw), 100);
    if (err != ESP_OK) {
        return err;
    }

    out->valid = ((raw[0] & 0x80U) == 0);
    out->second = bcd_to_bin(raw[0] & 0x7FU);
    out->minute = bcd_to_bin(raw[1] & 0x7FU);
    out->hour = bcd_to_bin(raw[2] & 0x3FU);
    out->day = bcd_to_bin(raw[3] & 0x3FU);
    out->weekday = raw[4] & 0x07U;
    out->month = bcd_to_bin(raw[5] & 0x1FU);
    out->year = (uint16_t)(2000 + bcd_to_bin(raw[6]));

    return ESP_OK;
}

esp_err_t pcf85063_set_datetime(const rtc_datetime_t *dt)
{
    if (dt == NULL || s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (dt->year < 2000 || dt->year > 2099 || dt->month < 1 || dt->month > 12 ||
        dt->day < 1 || dt->day > 31 || dt->hour > 23 || dt->minute > 59 || dt->second > 59) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t payload[8] = {
        PCF85063_REG_SEC,
        (uint8_t)(bin_to_bcd(dt->second) & 0x7FU), /* Clears OS bit */
        bin_to_bcd(dt->minute),
        bin_to_bcd(dt->hour),
        bin_to_bcd(dt->day),
        (uint8_t)(dt->weekday & 0x07U),
        bin_to_bcd(dt->month),
        bin_to_bcd((uint8_t)(dt->year - 2000)),
    };

    return i2c_master_transmit(s_dev, payload, sizeof(payload), 100);
}
