#include <stdlib.h>
#include <string.h>

#include "lauxlib.h"
#include "lua.h"
#include "rlcd_font.h"
#include "storage_fs.h"
#include "text_doc.h"

#define TEXT_DOC_MT "LuaWriterDeck.TextDoc"

const rlcd_font_t *lua_bindings_active_font(void);

/* ==================== fs module ==================== */

static int l_fs_exists(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    lua_pushboolean(L, storage_exists(path));
    return 1;
}

static int l_fs_is_dir(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    lua_pushboolean(L, storage_is_dir(path));
    return 1;
}

static int l_fs_mkdir(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    lua_pushboolean(L, storage_mkdir_p(path) == ESP_OK);
    return 1;
}

static int l_fs_list(lua_State *L)
{
    const char *dir = luaL_checkstring(L, 1);
    storage_dir_entry_t *entries = NULL;
    size_t count = 0;
    if (storage_list_dir(dir, &entries, &count) != ESP_OK) {
        lua_createtable(L, 0, 0);
        return 1;
    }

    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; i++) {
        lua_createtable(L, 0, 3);
        lua_pushstring(L, entries[i].name);
        lua_setfield(L, -2, "name");
        lua_pushboolean(L, entries[i].is_dir);
        lua_setfield(L, -2, "is_dir");
        lua_pushinteger(L, (lua_Integer)entries[i].size);
        lua_setfield(L, -2, "size");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    storage_free_dir_list(entries);
    return 1;
}

static int l_fs_read(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    char *buf = NULL;
    size_t len = 0;
    if (storage_read_file(path, &buf, &len) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L, buf, len);
    free(buf);
    return 1;
}

static int l_fs_write_atomic(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    size_t len = 0;
    const char *data = luaL_checklstring(L, 2, &len);
    lua_pushboolean(L, storage_write_atomic(path, data, len) == ESP_OK);
    return 1;
}

static int l_fs_remove(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    bool recursive = lua_toboolean(L, 2);
    esp_err_t err = recursive ? storage_remove_recursive(path) : storage_remove(path);
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static int l_fs_rename(lua_State *L)
{
    const char *old_p = luaL_checkstring(L, 1);
    const char *new_p = luaL_checkstring(L, 2);
    lua_pushboolean(L, storage_rename(old_p, new_p) == ESP_OK);
    return 1;
}

static int l_fs_info(lua_State *L)
{
    size_t total = 0, used = 0;
    if (storage_fs_info(&total, &used) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)total);
    lua_pushinteger(L, (lua_Integer)used);
    return 2;
}

static const luaL_Reg fs_lib[] = {
    {"exists", l_fs_exists},
    {"is_dir", l_fs_is_dir},
    {"mkdir", l_fs_mkdir},
    {"list", l_fs_list},
    {"read", l_fs_read},
    {"write_atomic", l_fs_write_atomic},
    {"remove", l_fs_remove},
    {"rename", l_fs_rename},
    {"info", l_fs_info},
    {NULL, NULL},
};

/* ==================== text / TextDoc userdata ==================== */

typedef struct {
    text_doc_t *doc;
} lua_text_doc_ud_t;

static text_doc_t *check_doc(lua_State *L, int idx)
{
    lua_text_doc_ud_t *ud = (lua_text_doc_ud_t *)luaL_checkudata(L, idx, TEXT_DOC_MT);
    if (ud->doc == NULL) {
        luaL_error(L, "TextDoc already closed");
    }
    return ud->doc;
}

static int l_text_new(lua_State *L)
{
    text_doc_t *doc = text_doc_create();
    if (doc == NULL) {
        return luaL_error(L, "out of PSRAM allocating TextDoc");
    }
    lua_text_doc_ud_t *ud = (lua_text_doc_ud_t *)lua_newuserdata(L, sizeof(lua_text_doc_ud_t));
    ud->doc = doc;
    luaL_getmetatable(L, TEXT_DOC_MT);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_text_open(lua_State *L)
{
    const char *path = luaL_checkstring(L, 1);
    text_doc_t *doc = text_doc_create();
    if (doc == NULL) {
        lua_pushnil(L);
        lua_pushstring(L, "out of memory");
        return 2;
    }
    esp_err_t err = text_doc_load(doc, path);
    if (err != ESP_OK) {
        text_doc_destroy(doc);
        lua_pushnil(L);
        lua_pushstring(L, esp_err_to_name(err));
        return 2;
    }
    lua_text_doc_ud_t *ud = (lua_text_doc_ud_t *)lua_newuserdata(L, sizeof(lua_text_doc_ud_t));
    ud->doc = doc;
    luaL_getmetatable(L, TEXT_DOC_MT);
    lua_setmetatable(L, -2);
    return 1;
}

static int l_doc_gc(lua_State *L)
{
    lua_text_doc_ud_t *ud = (lua_text_doc_ud_t *)luaL_checkudata(L, 1, TEXT_DOC_MT);
    if (ud->doc != NULL) {
        text_doc_destroy(ud->doc);
        ud->doc = NULL;
    }
    return 0;
}

static int l_doc_load(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    const char *path = luaL_checkstring(L, 2);
    lua_pushboolean(L, text_doc_load(doc, path) == ESP_OK);
    return 1;
}

static int l_doc_save(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    const char *path = luaL_checkstring(L, 2);
    lua_pushboolean(L, text_doc_save_atomic(doc, path) == ESP_OK);
    return 1;
}

static int l_doc_len(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)text_doc_len(doc));
    return 1;
}

static int l_doc_dirty(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_pushboolean(L, text_doc_dirty(doc));
    return 1;
}

static int l_doc_word_count(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)text_doc_word_count(doc));
    return 1;
}

static int l_doc_insert(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    size_t len = 0;
    const char *str = luaL_checklstring(L, 3, &len);
    if (pos < 0) pos = 0;
    lua_pushboolean(L, text_doc_insert(doc, (size_t)pos, str, len) == ESP_OK);
    return 1;
}

static int l_doc_delete(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    lua_Integer len = luaL_checkinteger(L, 3);
    if (pos < 0) pos = 0;
    if (len < 0) len = 0;
    lua_pushboolean(L, text_doc_delete(doc, (size_t)pos, (size_t)len) == ESP_OK);
    return 1;
}

static int l_doc_undo(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    size_t cursor = 0;
    if (text_doc_undo(doc, &cursor)) {
        lua_pushinteger(L, (lua_Integer)cursor);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

static int l_doc_redo(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    size_t cursor = 0;
    if (text_doc_redo(doc, &cursor)) {
        lua_pushinteger(L, (lua_Integer)cursor);
    } else {
        lua_pushnil(L);
    }
    return 1;
}

static int l_doc_sub(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    lua_Integer len = luaL_checkinteger(L, 3);
    if (pos < 0) pos = 0;
    if (len <= 0) {
        lua_pushstring(L, "");
        return 1;
    }
    if (len > 4096) len = 4096;
    char *buf = (char *)malloc((size_t)len + 1);
    if (buf == NULL) {
        return luaL_error(L, "out of memory");
    }
    size_t got = text_doc_read_slice(doc, (size_t)pos, (size_t)len, buf);
    lua_pushlstring(L, buf, got);
    free(buf);
    return 1;
}

static int l_doc_prev_word(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    if (pos < 0) pos = 0;
    lua_pushinteger(L, (lua_Integer)text_doc_prev_word(doc, (size_t)pos));
    return 1;
}

static int l_doc_next_word(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    if (pos < 0) pos = 0;
    lua_pushinteger(L, (lua_Integer)text_doc_next_word(doc, (size_t)pos));
    return 1;
}

static int l_doc_layout(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer max_w = luaL_checkinteger(L, 2);
    if (max_w < 16) max_w = 16;
    size_t count = text_doc_layout(doc, lua_bindings_active_font(), (uint16_t)max_w);
    lua_pushinteger(L, (lua_Integer)count);
    return 1;
}

static int l_doc_line_count(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_pushinteger(L, (lua_Integer)text_doc_line_count(doc));
    return 1;
}

static int l_doc_line(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer line_1 = luaL_checkinteger(L, 2);
    if (line_1 < 1) {
        lua_pushnil(L);
        return 1;
    }
    char buf[512];
    size_t start = 0, len = 0;
    if (!text_doc_get_line(doc, (size_t)(line_1 - 1), buf, sizeof(buf), &start, &len)) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, buf);
    lua_pushinteger(L, (lua_Integer)start);
    lua_pushinteger(L, (lua_Integer)len);
    return 3;
}

static int l_doc_pos_to_line_col(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer pos = luaL_checkinteger(L, 2);
    if (pos < 0) pos = 0;
    size_t line0 = 0, col_bytes = 0;
    int col_px = 0;
    text_doc_pos_to_line_col(doc, (size_t)pos, &line0, &col_bytes, &col_px);
    lua_pushinteger(L, (lua_Integer)(line0 + 1));
    lua_pushinteger(L, (lua_Integer)col_bytes);
    lua_pushinteger(L, (lua_Integer)col_px);
    return 3;
}

static int l_doc_line_px_to_pos(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_Integer line_1 = luaL_checkinteger(L, 2);
    lua_Integer target_px = luaL_checkinteger(L, 3);
    if (line_1 < 1) line_1 = 1;
    lua_pushinteger(L, (lua_Integer)text_doc_line_px_to_pos(doc, (size_t)(line_1 - 1), (int)target_px));
    return 1;
}

static int l_doc_find(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    size_t qlen = 0;
    const char *query = luaL_checklstring(L, 2, &qlen);
    lua_Integer start_pos = luaL_optinteger(L, 3, 0);
    bool forward = lua_isnone(L, 4) ? true : lua_toboolean(L, 4);
    bool case_sens = lua_toboolean(L, 5);
    if (start_pos < 0) start_pos = 0;

    int32_t found = text_doc_find(doc, query, qlen, (size_t)start_pos, forward, case_sens);
    if (found < 0) {
        lua_pushnil(L);
    } else {
        lua_pushinteger(L, (lua_Integer)found);
    }
    return 1;
}

static int l_doc_set_wal(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    const char *wal_path = luaL_optstring(L, 2, NULL);
    const char *doc_path = luaL_optstring(L, 3, NULL);
    text_doc_set_wal(doc, wal_path, doc_path);
    return 0;
}

static int l_doc_wal_sync(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    lua_pushboolean(L, text_doc_wal_sync(doc) == ESP_OK);
    return 1;
}

static int l_doc_wal_clear(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    text_doc_wal_clear(doc);
    return 0;
}

static int l_doc_wal_replay(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    const char *wal_path = luaL_checkstring(L, 2);
    size_t ops = 0;
    size_t last_cursor = 0;
    esp_err_t err = text_doc_wal_replay(doc, wal_path, &ops, &last_cursor);
    if (err != ESP_OK) {
        lua_pushnil(L);
        lua_pushstring(L, esp_err_to_name(err));
        return 2;
    }
    lua_pushinteger(L, (lua_Integer)ops);
    if (ops > 0) {
        lua_pushinteger(L, (lua_Integer)last_cursor);
    } else {
        lua_pushnil(L);
    }
    return 2;
}

static int l_text_wal_inspect(lua_State *L)
{
    const char *wal_path = luaL_checkstring(L, 1);
    char doc_path[256];
    size_t rec_count = 0;
    if (text_doc_wal_inspect(wal_path, doc_path, sizeof(doc_path), &rec_count) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, doc_path);
    lua_pushinteger(L, (lua_Integer)rec_count);
    return 2;
}

/* ==================== sd module ==================== */

static int l_sd_mounted(lua_State *L)
{
    lua_pushboolean(L, storage_sd_is_mounted());
    return 1;
}

static int l_sd_card_present(lua_State *L)
{
    lua_pushboolean(L, storage_sd_card_present());
    return 1;
}

static int l_sd_format_start(lua_State *L)
{
    bool erase = lua_toboolean(L, 1);
    esp_err_t err = storage_sd_format_start(erase);
    if (err != ESP_OK) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, esp_err_to_name(err));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_sd_format_status(lua_State *L)
{
    storage_sd_format_status_t st = {0};
    storage_sd_format_status(&st);
    lua_createtable(L, 0, 6);
    lua_pushboolean(L, st.active);
    lua_setfield(L, -2, "active");
    lua_pushboolean(L, st.done);
    lua_setfield(L, -2, "done");
    lua_pushboolean(L, st.ok);
    lua_setfield(L, -2, "ok");
    lua_pushinteger(L, st.percent);
    lua_setfield(L, -2, "percent");
    lua_pushstring(L, st.stage);
    lua_setfield(L, -2, "stage");
    lua_pushstring(L, st.error);
    lua_setfield(L, -2, "error");
    return 1;
}

static int l_sd_mount(lua_State *L)
{
    lua_pushboolean(L, storage_sd_mount() == ESP_OK);
    return 1;
}

static int l_sd_unmount(lua_State *L)
{
    lua_pushboolean(L, storage_sd_unmount() == ESP_OK);
    return 1;
}

static int l_sd_info(lua_State *L)
{
    uint64_t total = 0, free_b = 0;
    if (storage_sd_info(&total, &free_b) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)total);
    lua_pushinteger(L, (lua_Integer)free_b);
    return 2;
}

static int l_sd_mirror_file(lua_State *L)
{
    const char *project = luaL_checkstring(L, 1);
    const char *filename = luaL_checkstring(L, 2);
    lua_pushboolean(L, storage_sd_mirror_file(project, filename) == ESP_OK);
    return 1;
}

static int l_sd_mirror_all(lua_State *L)
{
    size_t copied = 0;
    if (storage_sd_mirror_all(&copied) != ESP_OK) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushinteger(L, (lua_Integer)copied);
    return 1;
}

static int l_sd_export_project(lua_State *L)
{
    const char *project = luaL_checkstring(L, 1);
    const char *ts = luaL_checkstring(L, 2);
    char out_name[128] = {0};
    esp_err_t err = storage_sd_export_project(project, ts, out_name, sizeof(out_name));
    if (err != ESP_OK) {
        lua_pushnil(L);
        lua_pushstring(L, (err == ESP_ERR_NOT_FOUND) ? "No text files in project" : esp_err_to_name(err));
        return 2;
    }
    lua_pushstring(L, out_name);
    return 1;
}

static int l_sd_list_import(lua_State *L)
{
    storage_dir_entry_t *entries = NULL;
    size_t count = 0;
    size_t skipped = 0;
    esp_err_t err = storage_sd_list_import(&entries, &count, &skipped);
    if (err != ESP_OK) {
        lua_pushnil(L);
        lua_pushstring(L, esp_err_to_name(err));
        return 2;
    }
    lua_createtable(L, 0, 2);
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; i++) {
        lua_createtable(L, 0, 2);
        lua_pushstring(L, entries[i].name);
        lua_setfield(L, -2, "name");
        lua_pushinteger(L, (lua_Integer)entries[i].size);
        lua_setfield(L, -2, "size");
        lua_rawseti(L, -2, (lua_Integer)(i + 1));
    }
    storage_free_dir_list(entries);
    lua_setfield(L, -2, "files");
    lua_pushinteger(L, (lua_Integer)skipped);
    lua_setfield(L, -2, "skipped");
    return 1;
}

static int l_sd_import_file(lua_State *L)
{
    const char *sd_filename = luaL_checkstring(L, 1);
    const char *target_proj = luaL_optstring(L, 2, NULL);
    int mode = (int)luaL_optinteger(L, 3, STORAGE_SD_IMPORT_FAIL_IF_EXISTS);

    char out_proj[64] = {0};
    char out_name[80] = {0};
    esp_err_t err = storage_sd_import_file(sd_filename, target_proj, (storage_sd_import_mode_t)mode,
                                           out_proj, sizeof(out_proj), out_name, sizeof(out_name));
    if (err == ESP_OK) {
        lua_pushboolean(L, 1);
        lua_pushstring(L, out_proj);
        lua_pushstring(L, out_name);
        return 3;
    }

    const char *code = "error";
    const char *msg = esp_err_to_name(err);
    if (err == ESP_ERR_INVALID_RESPONSE) {
        code = "exists";
        msg = "File already exists";
    } else if (err == ESP_ERR_INVALID_SIZE) {
        code = "too_large";
        msg = "File exceeds 4 MB limit";
    } else if (err == ESP_ERR_NO_MEM) {
        code = "no_space";
        msg = "Not enough flash space";
    } else if (err == ESP_ERR_INVALID_STATE) {
        code = "not_mounted";
        msg = "SD card not mounted";
    }
    lua_pushboolean(L, 0);
    lua_pushstring(L, code);
    lua_pushstring(L, msg);
    return 3;
}

static int l_sd_snapshot_file(lua_State *L)
{
    const char *project = luaL_checkstring(L, 1);
    const char *filename = luaL_checkstring(L, 2);
    const char *ts = luaL_checkstring(L, 3);
    int max_keep = (int)luaL_optinteger(L, 4, 20);
    lua_pushboolean(L, storage_sd_snapshot_file(project, filename, ts, max_keep) == ESP_OK);
    return 1;
}

static int l_sd_snapshot_doc(lua_State *L)
{
    text_doc_t *doc = check_doc(L, 1);
    const char *project = luaL_checkstring(L, 2);
    const char *filename = luaL_checkstring(L, 3);
    const char *ts = luaL_checkstring(L, 4);
    int max_keep = (int)luaL_optinteger(L, 5, 20);

    char *buf = NULL;
    size_t len = 0;
    if (text_doc_export_buf(doc, &buf, &len) != ESP_OK) {
        lua_pushboolean(L, 0);
        return 1;
    }
    esp_err_t err = storage_sd_snapshot_data(project, filename, buf, len, ts, max_keep);
    free(buf);
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static const luaL_Reg sd_lib[] = {
    {"mounted", l_sd_mounted},
    {"card_present", l_sd_card_present},
    {"mount", l_sd_mount},
    {"unmount", l_sd_unmount},
    {"format_start", l_sd_format_start},
    {"format_status", l_sd_format_status},
    {"info", l_sd_info},
    {"mirror_file", l_sd_mirror_file},
    {"mirror_all", l_sd_mirror_all},
    {"export_project", l_sd_export_project},
    {"list_import", l_sd_list_import},
    {"import_file", l_sd_import_file},
    {"snapshot_file", l_sd_snapshot_file},
    {"snapshot_doc", l_sd_snapshot_doc},
    {NULL, NULL},
};

/* ==================== usb module ==================== */

static int l_usb_msc_enter(lua_State *L)
{
    esp_err_t err = storage_usb_msc_enter();
    if (err != ESP_OK) {
        lua_pushboolean(L, 0);
        lua_pushstring(L, esp_err_to_name(err));
        return 2;
    }
    lua_pushboolean(L, 1);
    return 1;
}

static int l_usb_msc_exit(lua_State *L)
{
    esp_err_t err = storage_usb_msc_exit();
    lua_pushboolean(L, err == ESP_OK);
    return 1;
}

static int l_usb_msc_active(lua_State *L)
{
    lua_pushboolean(L, storage_usb_msc_is_active());
    return 1;
}

static int l_usb_msc_status(lua_State *L)
{
    lua_createtable(L, 0, 3);
    lua_pushboolean(L, storage_usb_msc_is_active());
    lua_setfield(L, -2, "active");
    lua_pushboolean(L, storage_usb_msc_host_attached());
    lua_setfield(L, -2, "attached");
    lua_pushboolean(L, storage_usb_msc_host_ejected());
    lua_setfield(L, -2, "ejected");
    return 1;
}

static const luaL_Reg usb_lib[] = {
    {"msc_enter", l_usb_msc_enter},
    {"msc_exit", l_usb_msc_exit},
    {"msc_active", l_usb_msc_active},
    {"msc_status", l_usb_msc_status},
    {NULL, NULL},
};

static const luaL_Reg text_lib[] = {
    {"new", l_text_new},
    {"open", l_text_open},
    {"wal_inspect", l_text_wal_inspect},
    {NULL, NULL},
};

static const luaL_Reg doc_methods[] = {
    {"load", l_doc_load},
    {"save", l_doc_save},
    {"close", l_doc_gc},
    {"len", l_doc_len},
    {"dirty", l_doc_dirty},
    {"word_count", l_doc_word_count},
    {"insert", l_doc_insert},
    {"delete", l_doc_delete},
    {"undo", l_doc_undo},
    {"redo", l_doc_redo},
    {"sub", l_doc_sub},
    {"prev_word", l_doc_prev_word},
    {"next_word", l_doc_next_word},
    {"layout", l_doc_layout},
    {"line_count", l_doc_line_count},
    {"line", l_doc_line},
    {"pos_to_line_col", l_doc_pos_to_line_col},
    {"line_px_to_pos", l_doc_line_px_to_pos},
    {"find", l_doc_find},
    {"set_wal", l_doc_set_wal},
    {"wal_sync", l_doc_wal_sync},
    {"wal_clear", l_doc_wal_clear},
    {"wal_replay", l_doc_wal_replay},
    {NULL, NULL},
};

void lua_register_text_fs_modules(lua_State *L)
{
    luaL_newlib(L, fs_lib);
    lua_setglobal(L, "fs");

    luaL_newmetatable(L, TEXT_DOC_MT);
    lua_pushcfunction(L, l_doc_gc);
    lua_setfield(L, -2, "__gc");
    luaL_newlib(L, doc_methods);
    lua_setfield(L, -2, "__index");
    lua_pop(L, 1);

    luaL_newlib(L, text_lib);
    lua_setglobal(L, "text");

    luaL_newlib(L, sd_lib);
    lua_setglobal(L, "sd");

    luaL_newlib(L, usb_lib);
    lua_setglobal(L, "usb");
}
