#include <inttypes.h>
#include <stdio.h>

#include "ble_hid_kbd.h"
#include "board_power.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_psram.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lua_runtime.h"
#include "nvs_flash.h"
#include "pcf85063_rtc.h"
#include "st7305_rlcd.h"
#include "storage_fs.h"

static const char *TAG = "lua_writer_deck";

extern const uint8_t boot_lua_start[] asm("_binary_boot_lua_start");
extern const uint8_t boot_lua_end[]   asm("_binary_boot_lua_end");

static void on_board_button(const board_btn_event_t *evt, void *ctx)
{
    (void)ctx;
    lua_runtime_push_button(evt);
}

static void on_ble_key(const ble_hid_key_event_t *evt, void *ctx)
{
    (void)ctx;
    lua_runtime_push_key(evt);
}

static void on_ble_state(const ble_hid_status_t *status, void *ctx)
{
    (void)ctx;
    lua_runtime_push_ble_state(status);
}

static void log_system_diagnostics(void)
{
    esp_chip_info_t chip_info;
    esp_chip_info(&chip_info);

    uint32_t flash_size = 0;
    esp_flash_get_size(NULL, &flash_size);

    size_t psram_size = esp_psram_is_initialized() ? esp_psram_get_size() : 0;
    size_t internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t spiram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    ESP_LOGI(TAG, "=== LuaWriterDeck Boot Diagnostics ===");
    ESP_LOGI(TAG, "Target: ESP32-S3 | Cores: %d | Rev: v%d.%d",
             chip_info.cores, chip_info.revision / 100, chip_info.revision % 100);
    ESP_LOGI(TAG, "Flash: %" PRIu32 " MB | PSRAM: %u MB (free: %u bytes)",
             flash_size / (1024 * 1024),
             (unsigned)(psram_size / (1024 * 1024)),
             (unsigned)spiram_free);
    ESP_LOGI(TAG, "Internal SRAM free: %u bytes", (unsigned)internal_free);

    const esp_partition_t *storage = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "storage");
    if (storage != NULL) {
        ESP_LOGI(TAG, "LittleFS partition '%s': offset=0x%06" PRIx32 ", size=%" PRIu32 " KB",
                 storage->label, storage->address, storage->size / 1024);
    }
}

static void lua_app_task(void *arg)
{
    (void)arg;
    size_t script_len = (size_t)(boot_lua_end - boot_lua_start);
    if (script_len > 0 && boot_lua_start[script_len - 1] == '\0') {
        script_len--;
    }

    ESP_LOGI(TAG, "Starting embedded boot.lua (%u bytes)", (unsigned)script_len);
    lua_runtime_exec_buffer((const char *)boot_lua_start, script_len, "boot.lua");

    ESP_LOGW(TAG, "boot.lua exited; idling");
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    log_system_diagnostics();

    ESP_ERROR_CHECK(storage_fs_init());
    if (storage_sd_init() != ESP_OK) {
        ESP_LOGW(TAG, "Continuing without MicroSD card");
    }
    ESP_ERROR_CHECK(rlcd_init(RLCD_ROTATION_LANDSCAPE));

    if (pcf85063_init() != ESP_OK) {
        ESP_LOGW(TAG, "Continuing without PCF85063 RTC");
    }

    ESP_ERROR_CHECK(lua_runtime_init());
    ESP_ERROR_CHECK(board_power_init(on_board_button, NULL));
    ESP_ERROR_CHECK(ble_hid_init(on_ble_key, on_ble_state, NULL));

    xTaskCreatePinnedToCore(lua_app_task, "lua_app", 12288, NULL, 4, NULL, 1);
}
