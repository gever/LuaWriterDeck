idf_component_register(
    SRCS
        "src/storage_fs.c"
        "src/storage_sd.c"
    INCLUDE_DIRS "include"
    EMBED_FILES
        "../../test/Frankenstein.txt"
        "../../main/CMD_type.lua"
    REQUIRES
        joltwallet__littlefs
        espressif__esp_tinyusb
        fatfs
        sdmmc
        esp_driver_sdmmc
        board_rlcd42
        hal
)
