#include "lua_runtime.h"

#include <stdlib.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

static const char *TAG = "lua_runtime";
static lua_State *s_L = NULL;

void lua_bindings_init_queue(void);
void lua_register_board_modules(lua_State *L);

/* Prefer 8 MB Octal PSRAM for Lua allocations, falling back to internal 8-bit RAM */
static void *psram_lua_alloc(void *ud, void *ptr, size_t osize, size_t nsize)
{
    (void)ud;
    (void)osize;
    if (nsize == 0) {
        free(ptr);
        return NULL;
    }
    void *p = heap_caps_realloc(ptr, nsize, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (p == NULL) {
        p = heap_caps_realloc(ptr, nsize, MALLOC_CAP_8BIT);
    }
    return p;
}

esp_err_t lua_runtime_init(void)
{
    if (s_L != NULL) {
        return ESP_OK;
    }

    lua_bindings_init_queue();

    s_L = lua_newstate(psram_lua_alloc, NULL);
    if (s_L == NULL) {
        ESP_LOGE(TAG, "Failed to allocate Lua 5.4 state");
        return ESP_ERR_NO_MEM;
    }

    luaL_openlibs(s_L);
    lua_register_board_modules(s_L);

    ESP_LOGI(TAG, "Lua %s.%s.%s runtime initialized in PSRAM",
             LUA_VERSION_MAJOR, LUA_VERSION_MINOR, LUA_VERSION_RELEASE);
    return ESP_OK;
}

esp_err_t lua_runtime_exec_buffer(const char *code, size_t len, const char *chunk_name)
{
    if (s_L == NULL || code == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    int err = luaL_loadbuffer(s_L, code, len, chunk_name ? chunk_name : "chunk");
    if (err != LUA_OK) {
        ESP_LOGE(TAG, "Lua load error: %s", lua_tostring(s_L, -1));
        lua_pop(s_L, 1);
        return ESP_FAIL;
    }

    err = lua_pcall(s_L, 0, 0, 0);
    if (err != LUA_OK) {
        ESP_LOGE(TAG, "Lua runtime error: %s", lua_tostring(s_L, -1));
        lua_pop(s_L, 1);
        return ESP_FAIL;
    }

    return ESP_OK;
}
