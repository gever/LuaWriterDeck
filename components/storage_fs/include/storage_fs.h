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
#define STORAGE_SD_MIRROR   "/sdcard/mirror"
#define STORAGE_SD_BACKUPS  "/sdcard/backups"
#define STORAGE_SD_EXPORT   "/sdcard/export"
#define STORAGE_SD_IMPORT   "/sdcard/import"
#define STORAGE_SD_IMPORTED "/sdcard/import/imported"
#define STORAGE_SD_README   "/sdcard/README.txt"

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

typedef enum {
    STORAGE_SD_IMPORT_FAIL_IF_EXISTS = 0,
    STORAGE_SD_IMPORT_OVERWRITE = 1,
    STORAGE_SD_IMPORT_KEEP_BOTH = 2,
} storage_sd_import_mode_t;

esp_err_t storage_sd_ensure_layout(void);

/** Mirror one file from /lfs/projects/<project>/<file> to /sdcard/mirror/ if changed. */
esp_err_t storage_sd_mirror_file(const char *project, const char *filename);
/** Mirror all projects/files from /lfs/projects to /sdcard/mirror (only changed/missing). */
esp_err_t storage_sd_mirror_all(size_t *out_copied);

/** Concatenate all files in /lfs/projects/<project>/ into /sdcard/export/<project>_<ts>.txt. */
esp_err_t storage_sd_export_project(const char *project, const char *timestamp_str,
                                    char *out_filename, size_t out_cap);

/** List valid importable files (.txt, .md, .lua) in /sdcard/import/. */
esp_err_t storage_sd_list_import(storage_dir_entry_t **out_entries, size_t *out_count, size_t *out_skipped);

/** Import one file from /sdcard/import/<sd_filename> into /lfs/projects/<target_project>/. */
esp_err_t storage_sd_import_file(const char *sd_filename, const char *target_project,
                                 storage_sd_import_mode_t collision_mode,
                                 char *out_proj, size_t out_proj_cap,
                                 char *out_dest_name, size_t out_name_cap);

/** Save an RTC-timestamped snapshot under /sdcard/backups/<project>/ and prune oldest > max_keep. */
esp_err_t storage_sd_snapshot_file(const char *project, const char *filename,
                                   const char *timestamp_str, int max_keep);
esp_err_t storage_sd_snapshot_data(const char *project, const char *filename,
                                   const void *data, size_t len,
                                   const char *timestamp_str, int max_keep);

/* ==================== USB-C Mass Storage Mode (TinyUSB MSC) ==================== */

esp_err_t storage_usb_msc_enter(void);
esp_err_t storage_usb_msc_exit(void);
bool storage_usb_msc_is_active(void);
bool storage_usb_msc_host_attached(void);
bool storage_usb_msc_host_ejected(void);

#ifdef __cplusplus
}
#endif
