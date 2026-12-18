file(GLOB LUA_CORE_SRCS "lua/*.c")

idf_component_register(
    SRCS
        ${LUA_CORE_SRCS}
        "src/lua_runtime.c"
        "src/lua_bindings.c"
        "src/lua_text_fs_bindings.c"
    INCLUDE_DIRS
        "include"
        "lua"
    REQUIRES
        board_rlcd42
        ble_hid
        storage_fs
        text_engine
        esp_timer
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -include "${CMAKE_CURRENT_SOURCE_DIR}/include/lua_esp_config.h"
    -Wno-unused-but-set-variable
    -Wno-maybe-uninitialized
)
