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

#define STORAGE_SD_MOUNT    "/sdcard"
#define STORAGE_SD_PROJECTS "/sdcard/projects"
#define STORAGE_SD_BACKUPS  "/sdcard/.backups"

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

/** Incremental IEEE 802.3 CRC32 (pass crc=0 for initial call). */
uint32_t storage_crc32(uint32_t crc, const void *data, size_t len);
esp_err_t storage_file_crc32(const char *path, uint32_t *out_crc, size_t *out_size);

/* ==================== MicroSD (FAT32) & Mirroring ==================== */

esp_err_t storage_sd_init(void);
bool storage_sd_is_mounted(void);
bool storage_sd_card_present(void);
esp_err_t storage_sd_mount(void);
esp_err_t storage_sd_unmount(void);
esp_err_t storage_sd_info(uint64_t *total_bytes, uint64_t *free_bytes);

typedef struct {
    bool active;
    bool done;
    bool ok;
    uint8_t percent;
    char stage[48];
    char error[64];
} storage_sd_format_status_t;

esp_err_t storage_sd_format_start(bool erase);
void storage_sd_format_status(storage_sd_format_status_t *out_status);

/** Mirror one file from /lfs/projects/<project>/<file> to /sdcard/projects/ if changed. */
esp_err_t storage_sd_mirror_file(const char *project, const char *filename);
/** Mirror all projects/files from /lfs/projects to /sdcard/projects (only changed/missing). */
esp_err_t storage_sd_mirror_all(size_t *out_copied);
/** Propagate rename/delete under projects/ to /sdcard/projects/ when mounted. */
esp_err_t storage_sd_sync_rename(const char *old_rel, const char *new_rel);
esp_err_t storage_sd_sync_delete(const char *rel_path, bool recursive);

/** Save an RTC-timestamped snapshot under /sdcard/.backups/<project>/ and prune oldest > max_keep. */
esp_err_t storage_sd_snapshot_file(const char *project, const char *filename,
                                   const char *timestamp_str, int max_keep);
esp_err_t storage_sd_snapshot_data(const char *project, const char *filename,
                                   const void *data, size_t len,
                                   const char *timestamp_str, int max_keep);

/* ==================== USB-C Mass Storage Mode (TinyUSB MSC) ==================== */

esp_err_t storage_usb_msc_enter(void);
esp_err_t storage_usb_msc_exit(const char *active_rel_path,
                               size_t *out_updated, size_t *out_added,
                               bool *out_active_changed);
bool storage_usb_msc_is_active(void);
bool storage_usb_msc_host_attached(void);
bool storage_usb_msc_host_ejected(void);

/** Helper for reconciling host-modified/added .txt/.md files between two directory trees. */
esp_err_t storage_reconcile_trees(const char *sd_projects_root,
                                  const char *lfs_projects_root,
                                  const char *manifest_path,
                                  const char *active_rel_path,
                                  size_t *out_updated, size_t *out_added,
                                  bool *out_active_changed);
esp_err_t storage_write_manifest(const char *projects_root, const char *manifest_path);

#ifdef __cplusplus
}
#endif
