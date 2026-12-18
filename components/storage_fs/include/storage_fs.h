#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_LFS_MOUNT   "/lfs"
#define STORAGE_PROJECTS    "/lfs/projects"
#define STORAGE_STATE_DIR   "/lfs/.state"

typedef struct {
    char name[256];
    bool is_dir;
    uint32_t size;
} storage_dir_entry_t;

esp_err_t storage_fs_init(void);
esp_err_t storage_fs_info(size_t *total_bytes, size_t *used_bytes);

bool storage_exists(const char *path);
bool storage_is_dir(const char *path);
esp_err_t storage_mkdir_p(const char *path);

/** Write data to `<path>.tmp`, flush+fsync, and atomically rename over `<path>`. */
esp_err_t storage_write_atomic(const char *path, const void *data, size_t len);

/** Read entire file into PSRAM/heap buffer (caller must free). */
esp_err_t storage_read_file(const char *path, char **out_buf, size_t *out_len);

esp_err_t storage_list_dir(const char *dir_path, storage_dir_entry_t **out_entries, size_t *out_count);
void storage_free_dir_list(storage_dir_entry_t *entries);

esp_err_t storage_remove(const char *path);
esp_err_t storage_remove_recursive(const char *path);
esp_err_t storage_rename(const char *old_path, const char *new_path);

#ifdef __cplusplus
}
#endif
