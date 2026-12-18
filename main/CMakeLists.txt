idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "boot.lua"
    REQUIRES
        nvs_flash
        spi_flash
        esp_psram
        esp_partition
        board_rlcd42
        ble_hid
        storage_fs
        lua_runtime
)
