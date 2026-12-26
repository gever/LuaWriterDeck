idf_component_register(
    SRCS
        "src/storage_fs.c"
        "src/storage_sd.c"
    INCLUDE_DIRS "include"
    EMBED_FILES
        "../../main/CMD_type.lua"
        "../../test/turtle_test.lua"
    REQUIRES
        joltwallet__littlefs
        espressif__esp_tinyusb
        fatfs
        sdmmc
        esp_driver_sdmmc
        nvs_flash
        board_rlcd42
        hal
)
