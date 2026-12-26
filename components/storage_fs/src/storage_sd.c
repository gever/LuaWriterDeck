#include "storage_fs.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "board_pins.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdmmc_host.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hal/usb_serial_jtag_hal.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"

static const char *TAG = "storage_sd";

#define SD_MANIFEST_PATH    STORAGE_STATE_DIR "/sd_manifest.txt"
#define COPY_CHUNK_SIZE     4096

static sdmmc_card_t *s_card = NULL;
static tinyusb_msc_storage_handle_t s_msc_hdl = NULL;
static bool s_sd_mounted_app = false;
static bool s_usb_msc_active = false;
static volatile bool s_usb_attached = false;
static volatile bool s_host_ejected = false;
static portMUX_TYPE s_fmt_spinlock = portMUX_INITIALIZER_UNLOCKED;
static storage_sd_format_status_t s_fmt_status = {0};

static bool has_doc_extension(const char *name)
{
    if (name == NULL || name[0] == '\0' || name[0] == '.') {
        return false;
    }
    const char *dot = strrchr(name, '.');
    if (dot == NULL) {
        return false;
    }
    return (strcasecmp(dot, ".txt") == 0 || strcasecmp(dot, ".md") == 0);
}

static bool should_reconcile_file(const char *proj_name, const char *file_name)
{
    if (has_doc_extension(file_name)) {
        return true;
    }
    if (proj_name != NULL && strcmp(proj_name, "_lua") == 0 &&
        file_name != NULL && file_name[0] != '\0' && file_name[0] != '.') {
        const char *dot = strrchr(file_name, '.');
        return (dot != NULL && strcasecmp(dot, ".lua") == 0);
    }
    return false;
}

static bool is_valid_project_dir(const char *name)
{
    if (name == NULL || name[0] == '\0' || name[0] == '.') {
        return false;
    }
    if (strcasecmp(name, "System Volume Information") == 0) {
        return false;
    }
    return true;
}

static esp_err_t copy_file_atomic(const char *src_path, const char *dst_path)
{
    char tmp_path[780];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dst_path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return ESP_ERR_INVALID_SIZE;
    }

    FILE *in = fopen(src_path, "rb");
    if (in == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    FILE *out = fopen(tmp_path, "wb");
    if (out == NULL) {
        fclose(in);
        return ESP_FAIL;
    }

    uint8_t *buf = (uint8_t *)malloc(COPY_CHUNK_SIZE);
    if (buf == NULL) {
        fclose(in);
        fclose(out);
        unlink(tmp_path);
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = ESP_OK;
    while (true) {
        size_t r = fread(buf, 1, COPY_CHUNK_SIZE, in);
        if (r > 0 && fwrite(buf, 1, r, out) != r) {
            err = ESP_FAIL;
            break;
        }
        if (r < COPY_CHUNK_SIZE) {
            if (ferror(in)) {
                err = ESP_FAIL;
            }
            break;
        }
    }

    free(buf);
    fclose(in);

    if (err == ESP_OK && (fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        err = ESP_FAIL;
    }
    fclose(out);

    if (err != ESP_OK) {
        unlink(tmp_path);
        return err;
    }

    if (rename(tmp_path, dst_path) != 0) {
        /* FatFS f_rename refuses to overwrite existing files (FR_EXIST / EEXIST) */
        if (errno == EEXIST && unlink(dst_path) == 0 && rename(tmp_path, dst_path) == 0) {
            return ESP_OK;
        }
        ESP_LOGE(TAG, "copy_file_atomic rename %s -> %s failed (errno=%d)", tmp_path, dst_path, errno);
        unlink(tmp_path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static bool files_differ(const char *path_a, const char *path_b)
{
    struct stat sa = {0}, sb = {0};
    if (stat(path_a, &sa) != 0 || stat(path_b, &sb) != 0) {
        return true;
    }
    if (sa.st_size != sb.st_size) {
        return true;
    }
    uint32_t ca = 0, cb = 0;
    if (storage_file_crc32(path_a, &ca, NULL) != ESP_OK ||
        storage_file_crc32(path_b, &cb, NULL) != ESP_OK) {
        return true;
    }
    return ca != cb;
}

static void msc_storage_cb(tinyusb_msc_storage_handle_t handle, tinyusb_msc_event_t *event, void *arg)
{
    (void)handle;
    (void)arg;
    if (event->id == TINYUSB_MSC_EVENT_MOUNT_COMPLETE) {
        if (event->mount_point == TINYUSB_MSC_STORAGE_MOUNT_APP) {
            s_sd_mounted_app = true;
            if (s_usb_msc_active) {
                s_host_ejected = true;
            }
        } else {
            s_sd_mounted_app = false;
        }
    } else if (event->id == TINYUSB_MSC_EVENT_MOUNT_FAILED) {
        ESP_LOGW(TAG, "TinyUSB MSC mount/unmount event failed");
    }
}

static void usb_device_event_cb(tinyusb_event_t *event, void *arg)
{
    (void)arg;
    if (event->id == TINYUSB_EVENT_ATTACHED) {
        s_usb_attached = true;
        s_host_ejected = false;
    } else if (event->id == TINYUSB_EVENT_DETACHED) {
        s_usb_attached = false;
    }
}

static esp_err_t sdmmc_probe_card(sdmmc_card_t **out_card)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = BOARD_SD_PIN_CLK;
    slot.cmd = BOARD_SD_PIN_CMD;
    slot.d0 = BOARD_SD_PIN_D0;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    sdmmc_card_t *card = (sdmmc_card_t *)calloc(1, sizeof(sdmmc_card_t));
    if (card == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = (*host.init)();
    if (err != ESP_OK) {
        free(card);
        return err;
    }

    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err != ESP_OK) {
        (*host.deinit)();
        free(card);
        return err;
    }

    err = sdmmc_card_init(&host, card);
    if (err != ESP_OK) {
        (*host.deinit)();
        free(card);
        return ESP_ERR_NOT_FOUND;
    }

    *out_card = card;
    return ESP_OK;
}

esp_err_t storage_sd_mount(void)
{
    if (s_usb_msc_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_sd_mounted_app && storage_is_dir(STORAGE_SD_MOUNT)) {
        return ESP_OK;
    }

    if (s_msc_hdl == NULL) {
        esp_err_t err = sdmmc_probe_card(&s_card);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "MicroSD card not detected (%s)", esp_err_to_name(err));
            return err;
        }

        tinyusb_msc_storage_config_t cfg = {
            .mount_point = TINYUSB_MSC_STORAGE_MOUNT_APP,
            .medium.card = s_card,
            .fat_fs = {
                .base_path = STORAGE_SD_MOUNT,
                .config = {
                    .max_files = 8,
                    .allocation_unit_size = 16 * 1024,
                },
                .do_not_format = true,
                .format_flags = 0,
            },
        };

        err = tinyusb_msc_new_storage_sdmmc(&cfg, &s_msc_hdl);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "MicroSD FAT32 mount failed: %s", esp_err_to_name(err));
            sdmmc_host_deinit();
            free(s_card);
            s_card = NULL;
            s_msc_hdl = NULL;
            return err;
        }
        tinyusb_msc_set_storage_callback(msc_storage_cb, NULL);
    } else {
        esp_err_t err = tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_APP);
        if (err != ESP_OK) {
            return err;
        }
    }

    if (!storage_exists(STORAGE_SD_MOUNT)) {
        s_sd_mounted_app = false;
        if (s_msc_hdl != NULL) {
            tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_USB);
            tinyusb_msc_delete_storage(s_msc_hdl);
            s_msc_hdl = NULL;
        }
        if (s_card != NULL) {
            sdmmc_host_deinit();
            free(s_card);
            s_card = NULL;
        }
        return ESP_FAIL;
    }

    s_sd_mounted_app = true;
    storage_mkdir_p(STORAGE_SD_PROJECTS);
    storage_mkdir_p(STORAGE_SD_BACKUPS);

    uint64_t total = 0, free_b = 0;
    if (storage_sd_info(&total, &free_b) == ESP_OK) {
        ESP_LOGI(TAG, "MicroSD mounted at %s (%llu MB free / %llu MB total)",
                 STORAGE_SD_MOUNT,
                 (unsigned long long)(free_b / (1024ULL * 1024ULL)),
                 (unsigned long long)(total / (1024ULL * 1024ULL)));
    }
    return ESP_OK;
}

esp_err_t storage_sd_init(void)
{
    return storage_sd_mount();
}

bool storage_sd_is_mounted(void)
{
    return s_sd_mounted_app && !s_usb_msc_active;
}

esp_err_t storage_sd_unmount(void)
{
    if (s_usb_msc_active) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_msc_hdl != NULL) {
        if (!s_sd_mounted_app) {
            tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_USB);
        }
        esp_err_t err = tinyusb_msc_delete_storage(s_msc_hdl);
        if (err != ESP_OK) {
            return err;
        }
        s_msc_hdl = NULL;
    }
    if (s_card != NULL) {
        sdmmc_host_deinit();
        free(s_card);
        s_card = NULL;
    }
    s_sd_mounted_app = false;
    return ESP_OK;
}

bool storage_sd_card_present(void)
{
    if (s_usb_msc_active || storage_sd_is_mounted() || s_card != NULL) {
        return true;
    }
    bool fmt_active = false;
    portENTER_CRITICAL(&s_fmt_spinlock);
    fmt_active = s_fmt_status.active;
    portEXIT_CRITICAL(&s_fmt_spinlock);
    if (fmt_active) {
        return true;
    }
    sdmmc_card_t *card = NULL;
    if (sdmmc_probe_card(&card) == ESP_OK) {
        sdmmc_host_deinit();
        free(card);
        return true;
    }
    return false;
}

static void set_fmt_progress(uint8_t percent, const char *stage)
{
    portENTER_CRITICAL(&s_fmt_spinlock);
    s_fmt_status.percent = percent;
    if (stage != NULL) {
        strlcpy(s_fmt_status.stage, stage, sizeof(s_fmt_status.stage));
    }
    portEXIT_CRITICAL(&s_fmt_spinlock);
}

static void finish_fmt_status(bool ok, uint8_t percent, const char *stage, const char *error)
{
    portENTER_CRITICAL(&s_fmt_spinlock);
    s_fmt_status.active = false;
    s_fmt_status.done = true;
    s_fmt_status.ok = ok;
    s_fmt_status.percent = percent;
    if (stage != NULL) {
        strlcpy(s_fmt_status.stage, stage, sizeof(s_fmt_status.stage));
    }
    if (error != NULL) {
        strlcpy(s_fmt_status.error, error, sizeof(s_fmt_status.error));
    } else {
        s_fmt_status.error[0] = '\0';
    }
    portEXIT_CRITICAL(&s_fmt_spinlock);
}

static esp_err_t zero_sector_range(sdmmc_card_t *card, size_t start_sector, size_t sector_count,
                                   void *zero_buf, size_t buf_sectors)
{
    size_t done = 0;
    while (done < sector_count) {
        size_t chunk = sector_count - done;
        if (chunk > buf_sectors) {
            chunk = buf_sectors;
        }
        esp_err_t err = sdmmc_write_sectors(card, zero_buf, start_sector + done, chunk);
        if (err != ESP_OK) {
            return err;
        }
        done += chunk;
    }
    return ESP_OK;
}

static esp_err_t erase_card_with_progress(sdmmc_card_t *card, size_t total_sectors,
                                          void *zero_buf, size_t buf_sectors)
{
    const size_t chunks = (total_sectors >= 32) ? 32 : 1;
    const size_t step = total_sectors / chunks;
    bool use_write_fallback = false;

    for (size_t i = 0; i < chunks; i++) {
        size_t start = i * step;
        size_t count = (i == chunks - 1) ? (total_sectors - start) : step;
        if (count == 0) {
            continue;
        }
        char msg[48];
        uint8_t pct = (uint8_t)(5 + ((i * 70) / chunks));
        snprintf(msg, sizeof(msg), "Erasing card (%u%%)...", (unsigned)(((i + 1) * 100) / chunks));
        set_fmt_progress(pct, msg);

        esp_err_t err = sdmmc_erase_sectors(card, start, count, SDMMC_ERASE_ARG);
        if (err == ESP_ERR_NOT_SUPPORTED && i == 0) {
            use_write_fallback = true;
            break;
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "sdmmc_erase_sectors(%u, %u) failed: %s",
                     (unsigned)start, (unsigned)count, esp_err_to_name(err));
            return err;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    if (use_write_fallback) {
        /* Fallback if CMD38 erase is unsupported: zero first 8 MiB and tail metadata */
        size_t wipe_head = (total_sectors > 16384) ? 16384 : total_sectors;
        const size_t wchunks = 16;
        const size_t wstep = (wipe_head >= wchunks) ? (wipe_head / wchunks) : wipe_head;
        for (size_t pos = 0, idx = 0; pos < wipe_head; pos += wstep, idx++) {
            size_t cnt = (pos + wstep > wipe_head) ? (wipe_head - pos) : wstep;
            char msg[48];
            uint8_t pct = (uint8_t)(5 + ((idx * 65) / wchunks));
            snprintf(msg, sizeof(msg), "Wiping sectors (%u%%)...", (unsigned)(((idx + 1) * 100) / wchunks));
            set_fmt_progress(pct, msg);
            esp_err_t err = zero_sector_range(card, pos, cnt, zero_buf, buf_sectors);
            if (err != ESP_OK) {
                return err;
            }
        }
    }

    return sdmmc_get_status(card);
}

static void sd_format_task(void *arg)
{
    bool erase = ((uintptr_t)arg != 0);
    sdmmc_card_t *card = NULL;
    BYTE pdrv = FF_DRV_NOT_USED;
    void *workbuf = NULL;
    void *zero_buf = NULL;

    set_fmt_progress(2, "Unmounting MicroSD...");
    esp_err_t err = storage_sd_unmount();
    if (err != ESP_OK) {
        finish_fmt_status(false, 0, "Unmount failed", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    set_fmt_progress(5, "Probing MicroSD...");
    err = sdmmc_probe_card(&card);
    if (err != ESP_OK || card == NULL) {
        finish_fmt_status(false, 0, "No MicroSD card", "No MicroSD card detected");
        vTaskDelete(NULL);
        return;
    }

    size_t sector_size = card->csd.sector_size ? card->csd.sector_size : 512;
    size_t total_sectors = card->csd.capacity;
    size_t buf_sectors = 32;
    zero_buf = heap_caps_calloc(1, buf_sectors * sector_size, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (zero_buf == NULL) {
        buf_sectors = 8;
        zero_buf = heap_caps_calloc(1, buf_sectors * sector_size, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    }
    if (zero_buf == NULL) {
        sdmmc_host_deinit();
        free(card);
        finish_fmt_status(false, 0, "Out of memory", "DMA buffer alloc failed");
        vTaskDelete(NULL);
        return;
    }

    if (erase) {
        err = erase_card_with_progress(card, total_sectors, zero_buf, buf_sectors);
        if (err != ESP_OK) {
            free(zero_buf);
            sdmmc_host_deinit();
            free(card);
            finish_fmt_status(false, 0, "Erase failed", esp_err_to_name(err));
            vTaskDelete(NULL);
            return;
        }
    }

    /* Always clear MBR + primary/backup GPT headers regardless of prior card format */
    set_fmt_progress(erase ? 78 : 20, "Clearing partition table...");
    size_t head_clear = (total_sectors > 34) ? 34 : total_sectors;
    err = zero_sector_range(card, 0, head_clear, zero_buf, buf_sectors);
    if (err == ESP_OK && total_sectors > 68) {
        err = zero_sector_range(card, total_sectors - 33, 33, zero_buf, buf_sectors);
    }
    free(zero_buf);
    zero_buf = NULL;
    if (err != ESP_OK) {
        sdmmc_host_deinit();
        free(card);
        finish_fmt_status(false, 0, "Write failed", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    set_fmt_progress(erase ? 82 : 35, "Formatting FAT32...");
    if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == FF_DRV_NOT_USED) {
        sdmmc_host_deinit();
        free(card);
        finish_fmt_status(false, 0, "Format failed", "No free FatFs drive slot");
        vTaskDelete(NULL);
        return;
    }
    ff_diskio_register_sdmmc(pdrv, card);

    size_t workbuf_size = 32768;
    workbuf = ff_memalloc(workbuf_size);
    if (workbuf == NULL) {
        workbuf_size = 4096;
        workbuf = ff_memalloc(workbuf_size);
    }
    if (workbuf == NULL) {
        ff_diskio_unregister(pdrv);
        sdmmc_host_deinit();
        free(card);
        finish_fmt_status(false, 0, "Out of memory", "FatFs workbuf alloc failed");
        vTaskDelete(NULL);
        return;
    }

    char drv[3] = {(char)('0' + pdrv), ':', 0};
    MKFS_PARM opt = {
        .fmt = FM_FAT32,
        .n_fat = 2,
        .align = 0,
        .n_root = 0,
        .au_size = 0,
    };
    FRESULT fres = f_mkfs(drv, &opt, workbuf, (UINT)workbuf_size);
    if (fres == FR_MKFS_ABORTED) {
        /* Fallback to auto FAT16/FAT12 for tiny (<64 MB) cards */
        opt.fmt = FM_ANY;
        fres = f_mkfs(drv, &opt, workbuf, (UINT)workbuf_size);
    }

    ff_memfree(workbuf);
    workbuf = NULL;
    ff_diskio_unregister(pdrv);
    sdmmc_host_deinit();
    free(card);
    card = NULL;

    if (fres != FR_OK) {
        char emsg[64];
        snprintf(emsg, sizeof(emsg), "f_mkfs error (%d)", (int)fres);
        finish_fmt_status(false, 0, "Format failed", emsg);
        vTaskDelete(NULL);
        return;
    }

    set_fmt_progress(94, "Mounting MicroSD...");
    err = storage_sd_mount();
    if (err != ESP_OK) {
        finish_fmt_status(false, 94, "Mount failed", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "MicroSD formatted successfully (erase=%d)", erase ? 1 : 0);
    finish_fmt_status(true, 100, "Complete", NULL);
    vTaskDelete(NULL);
}

esp_err_t storage_sd_format_start(bool erase)
{
    if (s_usb_msc_active) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_fmt_spinlock);
    if (s_fmt_status.active) {
        portEXIT_CRITICAL(&s_fmt_spinlock);
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_fmt_status, 0, sizeof(s_fmt_status));
    s_fmt_status.active = true;
    strlcpy(s_fmt_status.stage, "Starting...", sizeof(s_fmt_status.stage));
    portEXIT_CRITICAL(&s_fmt_spinlock);

    BaseType_t ok = xTaskCreate(sd_format_task, "sd_fmt", 6144, (void *)(uintptr_t)(erase ? 1 : 0), 4, NULL);
    if (ok != pdPASS) {
        finish_fmt_status(false, 0, "Failed to start", "Task alloc failed");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void storage_sd_format_status(storage_sd_format_status_t *out_status)
{
    if (out_status == NULL) {
        return;
    }
    portENTER_CRITICAL(&s_fmt_spinlock);
    *out_status = s_fmt_status;
    portEXIT_CRITICAL(&s_fmt_spinlock);
}

esp_err_t storage_sd_info(uint64_t *total_bytes, uint64_t *free_bytes)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_vfs_fat_info(STORAGE_SD_MOUNT, total_bytes, free_bytes);
}

/* ==================== Mirroring & Snapshots ==================== */

esp_err_t storage_sd_mirror_file(const char *project, const char *filename)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || filename == NULL || !is_valid_project_dir(project)) {
        return ESP_ERR_INVALID_ARG;
    }

    char src_path[512];
    char dst_dir[512];
    char dst_path[768];
    snprintf(src_path, sizeof(src_path), "%.128s/%.128s/%.240s", STORAGE_PROJECTS, project, filename);
    snprintf(dst_dir, sizeof(dst_dir), "%.128s/%.128s", STORAGE_SD_PROJECTS, project);
    snprintf(dst_path, sizeof(dst_path), "%.300s/%.240s", dst_dir, filename);

    if (!storage_exists(src_path) || storage_is_dir(src_path)) {
        return ESP_ERR_NOT_FOUND;
    }
    if (!files_differ(src_path, dst_path)) {
        return ESP_OK;
    }

    esp_err_t err = storage_mkdir_p(dst_dir);
    if (err != ESP_OK) {
        return err;
    }
    err = copy_file_atomic(src_path, dst_path);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Mirrored %s/%s -> SD", project, filename);
    } else {
        ESP_LOGW(TAG, "Failed to mirror %s/%s -> SD (%s)", project, filename, esp_err_to_name(err));
    }
    return err;
}

esp_err_t storage_sd_mirror_all(size_t *out_copied)
{
    if (out_copied != NULL) {
        *out_copied = 0;
    }
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    DIR *pdir = opendir(STORAGE_PROJECTS);
    if (pdir == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t copied = 0;
    struct dirent *pent;
    while ((pent = readdir(pdir)) != NULL) {
        if (!is_valid_project_dir(pent->d_name)) {
            continue;
        }
        char lfs_proj[512];
        snprintf(lfs_proj, sizeof(lfs_proj), "%s/%s", STORAGE_PROJECTS, pent->d_name);
        if (!storage_is_dir(lfs_proj)) {
            continue;
        }

        char sd_proj[512];
        snprintf(sd_proj, sizeof(sd_proj), "%s/%s", STORAGE_SD_PROJECTS, pent->d_name);
        storage_mkdir_p(sd_proj);

        DIR *fdir = opendir(lfs_proj);
        if (fdir == NULL) {
            continue;
        }
        struct dirent *fent;
        while ((fent = readdir(fdir)) != NULL) {
            if (fent->d_name[0] == '.') {
                continue;
            }
            size_t nlen = strlen(fent->d_name);
            if (nlen > 4 && strcmp(fent->d_name + nlen - 4, ".tmp") == 0) {
                continue;
            }
            char src[768], dst[768];
            snprintf(src, sizeof(src), "%.300s/%.255s", lfs_proj, fent->d_name);
            snprintf(dst, sizeof(dst), "%.300s/%.255s", sd_proj, fent->d_name);
            if (storage_is_dir(src)) {
                continue;
            }
            if (files_differ(src, dst)) {
                if (copy_file_atomic(src, dst) == ESP_OK) {
                    copied++;
                } else {
                    ESP_LOGW(TAG, "Mirror copy failed: %s -> %s", src, dst);
                }
            }
        }
        closedir(fdir);
    }
    closedir(pdir);

    if (out_copied != NULL) {
        *out_copied = copied;
    }
    if (copied > 0) {
        ESP_LOGI(TAG, "Mirrored %u updated file(s) to MicroSD", (unsigned)copied);
    }
    return ESP_OK;
}

esp_err_t storage_sd_sync_rename(const char *old_rel, const char *new_rel)
{
    if (!storage_sd_is_mounted() || old_rel == NULL || new_rel == NULL) {
        return ESP_OK;
    }
    char old_sd[512], new_sd[512];
    snprintf(old_sd, sizeof(old_sd), "%s/%s", STORAGE_SD_PROJECTS, old_rel);
    snprintf(new_sd, sizeof(new_sd), "%s/%s", STORAGE_SD_PROJECTS, new_rel);
    if (storage_exists(old_sd) && (!storage_exists(new_sd) || strcasecmp(old_rel, new_rel) == 0)) {
        storage_rename(old_sd, new_sd);
    }
    return ESP_OK;
}

esp_err_t storage_sd_sync_delete(const char *rel_path, bool recursive)
{
    if (!storage_sd_is_mounted() || rel_path == NULL) {
        return ESP_OK;
    }
    char sd_path[512];
    snprintf(sd_path, sizeof(sd_path), "%s/%s", STORAGE_SD_PROJECTS, rel_path);
    if (storage_exists(sd_path)) {
        if (recursive) {
            storage_remove_recursive(sd_path);
        } else {
            storage_remove(sd_path);
        }
    }
    return ESP_OK;
}

static int cmp_str_asc(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static void prune_old_snapshots(const char *bak_dir, const char *filename, int max_keep,
                                const char **out_newest_name, char *newest_buf, size_t newest_cap)
{
    if (out_newest_name != NULL) {
        *out_newest_name = NULL;
    }
    DIR *dir = opendir(bak_dir);
    if (dir == NULL) {
        return;
    }

    size_t flen = strlen(filename);
    size_t cap = 32;
    size_t count = 0;
    char **names = (char **)malloc(cap * sizeof(char *));
    if (names == NULL) {
        closedir(dir);
        return;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        size_t elen = strlen(ent->d_name);
        if (elen <= flen + 5) {
            continue;
        }
        if (strncmp(ent->d_name, filename, flen) != 0 || ent->d_name[flen] != '.') {
            continue;
        }
        if (strcmp(ent->d_name + elen - 4, ".bak") != 0) {
            continue;
        }
        if (count >= cap) {
            cap *= 2;
            char **next = (char **)realloc(names, cap * sizeof(char *));
            if (next == NULL) {
                break;
            }
            names = next;
        }
        names[count] = strdup(ent->d_name);
        if (names[count] != NULL) {
            count++;
        }
    }
    closedir(dir);

    if (count > 1) {
        qsort(names, count, sizeof(char *), cmp_str_asc);
    }

    if (count > 0 && out_newest_name != NULL && newest_buf != NULL) {
        snprintf(newest_buf, newest_cap, "%.255s/%.255s", bak_dir, names[count - 1]);
        *out_newest_name = newest_buf;
    }

    if (max_keep > 0 && (int)count > max_keep) {
        size_t to_del = count - (size_t)max_keep;
        for (size_t i = 0; i < to_del; i++) {
            char full[768];
            snprintf(full, sizeof(full), "%.255s/%.255s", bak_dir, names[i]);
            unlink(full);
        }
    }

    for (size_t i = 0; i < count; i++) {
        free(names[i]);
    }
    free(names);
}

static void build_snapshot_path(const char *bak_dir, const char *filename,
                                const char *timestamp_str, char *out, size_t cap)
{
    snprintf(out, cap, "%.200s/%.160s.%.64s.bak", bak_dir, filename, timestamp_str);
    if (storage_exists(out)) {
        for (int s = 1; s < 10; s++) {
            snprintf(out, cap, "%.200s/%.160s.%.64s_%d.bak", bak_dir, filename, timestamp_str, s);
            if (!storage_exists(out)) {
                break;
            }
        }
    }
}

esp_err_t storage_sd_snapshot_file(const char *project, const char *filename,
                                   const char *timestamp_str, int max_keep)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || filename == NULL || timestamp_str == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char src_path[512];
    snprintf(src_path, sizeof(src_path), "%.64s/%.128s/%.240s", STORAGE_PROJECTS, project, filename);
    if (!storage_exists(src_path)) {
        return ESP_ERR_NOT_FOUND;
    }

    char bak_dir[512];
    snprintf(bak_dir, sizeof(bak_dir), "%.64s/%.128s", STORAGE_SD_BACKUPS, project);
    esp_err_t err = storage_mkdir_p(bak_dir);
    if (err != ESP_OK) {
        return err;
    }

    const char *newest = NULL;
    char newest_buf[768];
    prune_old_snapshots(bak_dir, filename, max_keep, &newest, newest_buf, sizeof(newest_buf));
    if (newest != NULL && !files_differ(src_path, newest)) {
        return ESP_OK; /* Identical to most recent snapshot */
    }

    char dst_path[768];
    build_snapshot_path(bak_dir, filename, timestamp_str, dst_path, sizeof(dst_path));

    err = copy_file_atomic(src_path, dst_path);
    if (err == ESP_OK) {
        prune_old_snapshots(bak_dir, filename, max_keep, NULL, NULL, 0);
        ESP_LOGI(TAG, "Snapshot saved: %s", dst_path);
    }
    return err;
}

esp_err_t storage_sd_snapshot_data(const char *project, const char *filename,
                                   const void *data, size_t len,
                                   const char *timestamp_str, int max_keep)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || filename == NULL || timestamp_str == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }

    char bak_dir[512];
    snprintf(bak_dir, sizeof(bak_dir), "%.64s/%.128s", STORAGE_SD_BACKUPS, project);
    esp_err_t err = storage_mkdir_p(bak_dir);
    if (err != ESP_OK) {
        return err;
    }

    const char *newest = NULL;
    char newest_buf[768];
    prune_old_snapshots(bak_dir, filename, max_keep, &newest, newest_buf, sizeof(newest_buf));
    if (newest != NULL) {
        uint32_t new_crc = storage_crc32(0, data, len);
        uint32_t old_crc = 0;
        size_t old_sz = 0;
        if (storage_file_crc32(newest, &old_crc, &old_sz) == ESP_OK && old_sz == len && old_crc == new_crc) {
            return ESP_OK;
        }
    }

    char dst_path[768];
    build_snapshot_path(bak_dir, filename, timestamp_str, dst_path, sizeof(dst_path));

    err = storage_write_atomic(dst_path, data, len);
    if (err == ESP_OK) {
        prune_old_snapshots(bak_dir, filename, max_keep, NULL, NULL, 0);
        ESP_LOGI(TAG, "Pre-delete snapshot saved: %s", dst_path);
    }
    return err;
}

/* ==================== Manifest & Reconciliation ==================== */

typedef struct {
    char rel_path[256];
    uint32_t size;
    uint32_t crc;
} manifest_entry_t;

esp_err_t storage_write_manifest(const char *projects_root, const char *manifest_path)
{
    if (projects_root == NULL || manifest_path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    char tmp_path[272];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", manifest_path);
    FILE *out = fopen(tmp_path, "wb");
    if (out == NULL) {
        return ESP_FAIL;
    }

    DIR *pdir = opendir(projects_root);
    if (pdir != NULL) {
        struct dirent *pent;
        while ((pent = readdir(pdir)) != NULL) {
            if (!is_valid_project_dir(pent->d_name)) {
                continue;
            }
            char proj_dir[512];
            snprintf(proj_dir, sizeof(proj_dir), "%s/%s", projects_root, pent->d_name);
            if (!storage_is_dir(proj_dir)) {
                continue;
            }
            DIR *fdir = opendir(proj_dir);
            if (fdir == NULL) {
                continue;
            }
            struct dirent *fent;
            while ((fent = readdir(fdir)) != NULL) {
                if (!should_reconcile_file(pent->d_name, fent->d_name)) {
                    continue;
                }
                char fpath[768];
                snprintf(fpath, sizeof(fpath), "%.300s/%.255s", proj_dir, fent->d_name);
                if (storage_is_dir(fpath)) {
                    continue;
                }
                uint32_t crc = 0;
                size_t sz = 0;
                if (storage_file_crc32(fpath, &crc, &sz) == ESP_OK) {
                    fprintf(out, "%s/%s\t%u\t%08x\n",
                            pent->d_name, fent->d_name, (unsigned)sz, (unsigned)crc);
                }
            }
            closedir(fdir);
        }
        closedir(pdir);
    }

    if (fflush(out) != 0 || fsync(fileno(out)) != 0) {
        fclose(out);
        unlink(tmp_path);
        return ESP_FAIL;
    }
    fclose(out);
    if (rename(tmp_path, manifest_path) != 0) {
        unlink(tmp_path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static manifest_entry_t *load_manifest(const char *manifest_path, size_t *out_count)
{
    *out_count = 0;
    FILE *f = fopen(manifest_path, "rb");
    if (f == NULL) {
        return NULL;
    }

    size_t cap = 32;
    size_t count = 0;
    manifest_entry_t *arr = (manifest_entry_t *)malloc(cap * sizeof(manifest_entry_t));
    if (arr == NULL) {
        fclose(f);
        return NULL;
    }

    char line[320];
    while (fgets(line, sizeof(line), f) != NULL) {
        char *tab1 = strchr(line, '\t');
        if (tab1 == NULL) continue;
        *tab1 = '\0';
        char *tab2 = strchr(tab1 + 1, '\t');
        if (tab2 == NULL) continue;
        *tab2 = '\0';

        if (count >= cap) {
            cap *= 2;
            manifest_entry_t *next = (manifest_entry_t *)realloc(arr, cap * sizeof(manifest_entry_t));
            if (next == NULL) break;
            arr = next;
        }
        manifest_entry_t *e = &arr[count++];
        snprintf(e->rel_path, sizeof(e->rel_path), "%.255s", line);
        e->size = (uint32_t)strtoul(tab1 + 1, NULL, 10);
        e->crc = (uint32_t)strtoul(tab2 + 1, NULL, 16);
    }

    fclose(f);
    *out_count = count;
    return arr;
}

static const manifest_entry_t *find_manifest_entry(const manifest_entry_t *arr, size_t count, const char *rel)
{
    for (size_t i = 0; i < count; i++) {
        if (strcmp(arr[i].rel_path, rel) == 0) {
            return &arr[i];
        }
    }
    return NULL;
}

esp_err_t storage_reconcile_trees(const char *sd_projects_root,
                                  const char *lfs_projects_root,
                                  const char *manifest_path,
                                  const char *active_rel_path,
                                  size_t *out_updated, size_t *out_added,
                                  bool *out_active_changed)
{
    if (out_updated) *out_updated = 0;
    if (out_added) *out_added = 0;
    if (out_active_changed) *out_active_changed = false;

    if (sd_projects_root == NULL || lfs_projects_root == NULL || manifest_path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t man_count = 0;
    manifest_entry_t *man = load_manifest(manifest_path, &man_count);

    DIR *pdir = opendir(sd_projects_root);
    if (pdir == NULL) {
        free(man);
        return ESP_ERR_NOT_FOUND;
    }

    size_t updated = 0;
    size_t added = 0;
    bool active_changed = false;

    struct dirent *pent;
    while ((pent = readdir(pdir)) != NULL) {
        if (!is_valid_project_dir(pent->d_name)) {
            continue;
        }
        char sd_proj[512];
        snprintf(sd_proj, sizeof(sd_proj), "%s/%s", sd_projects_root, pent->d_name);
        if (!storage_is_dir(sd_proj)) {
            continue;
        }

        DIR *fdir = opendir(sd_proj);
        if (fdir == NULL) {
            continue;
        }
        struct dirent *fent;
        while ((fent = readdir(fdir)) != NULL) {
            if (!should_reconcile_file(pent->d_name, fent->d_name)) {
                continue;
            }
            char sd_file[768];
            snprintf(sd_file, sizeof(sd_file), "%.300s/%.255s", sd_proj, fent->d_name);
            if (storage_is_dir(sd_file)) {
                continue;
            }

            char rel[256];
            snprintf(rel, sizeof(rel), "%.120s/%.120s", pent->d_name, fent->d_name);

            uint32_t sd_crc = 0;
            size_t sd_sz = 0;
            if (storage_file_crc32(sd_file, &sd_crc, &sd_sz) != ESP_OK) {
                continue;
            }

            const manifest_entry_t *old = find_manifest_entry(man, man_count, rel);
            if (old != NULL && old->size == (uint32_t)sd_sz && old->crc == sd_crc) {
                continue; /* Unchanged on host since MSC enter */
            }

            char lfs_proj[512], lfs_file[768];
            snprintf(lfs_proj, sizeof(lfs_proj), "%.240s/%.255s", lfs_projects_root, pent->d_name);
            snprintf(lfs_file, sizeof(lfs_file), "%.300s/%.255s", lfs_proj, fent->d_name);

            bool existed_on_lfs = storage_exists(lfs_file);
            if (existed_on_lfs && !files_differ(sd_file, lfs_file)) {
                continue;
            }

            storage_mkdir_p(lfs_proj);
            if (copy_file_atomic(sd_file, lfs_file) == ESP_OK) {
                if (existed_on_lfs) {
                    updated++;
                } else {
                    added++;
                }
                if (active_rel_path != NULL && strcmp(active_rel_path, rel) == 0) {
                    active_changed = true;
                }
            }
        }
        closedir(fdir);
    }
    closedir(pdir);
    free(man);

    if (out_updated) *out_updated = updated;
    if (out_added) *out_added = added;
    if (out_active_changed) *out_active_changed = active_changed;

    ESP_LOGI(TAG, "USB reconciliation complete: %u updated, %u added (deletions ignored)",
             (unsigned)updated, (unsigned)added);
    return ESP_OK;
}

/* ==================== TinyUSB MSC Mode ==================== */

esp_err_t storage_usb_msc_enter(void)
{
    if (s_usb_msc_active) {
        return ESP_OK;
    }
    if (!storage_sd_is_mounted()) {
        esp_err_t err = storage_sd_mount();
        if (err != ESP_OK) {
            return err;
        }
    }

    /* Record pre-USB manifest for host-change reconciliation */
    storage_write_manifest(STORAGE_SD_PROJECTS, SD_MANIFEST_PATH);

    /* Unmount /sdcard from VFS before exposing block device to USB host */
    esp_err_t err = tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_USB);
    if (err != ESP_OK) {
        return err;
    }
    s_sd_mounted_app = false;
    s_usb_attached = false;
    s_host_ejected = false;

    const tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG(usb_device_event_cb);
    err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tinyusb_driver_install failed: %s", esp_err_to_name(err));
        tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_APP);
        s_sd_mounted_app = storage_exists(STORAGE_SD_MOUNT);
        return err;
    }

    s_usb_msc_active = true;
    ESP_LOGI(TAG, "Entered USB-C Mass Storage mode");
    return ESP_OK;
}

esp_err_t storage_usb_msc_exit(const char *active_rel_path,
                               size_t *out_updated, size_t *out_added,
                               bool *out_active_changed)
{
    if (out_updated) *out_updated = 0;
    if (out_added) *out_added = 0;
    if (out_active_changed) *out_active_changed = false;

    if (!s_usb_msc_active) {
        return ESP_OK;
    }

    esp_err_t err = tinyusb_driver_uninstall();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "tinyusb_driver_uninstall returned %s", esp_err_to_name(err));
    }

    /* Hand internal FSLS USB PHY back to USB Serial/JTAG for console & flashing */
    usb_serial_jtag_hal_phy_set_external(NULL, false);

    s_usb_msc_active = false;
    s_usb_attached = false;
    s_host_ejected = false;

    if (s_msc_hdl != NULL) {
        tinyusb_msc_set_storage_mount_point(s_msc_hdl, TINYUSB_MSC_STORAGE_MOUNT_APP);
        for (int i = 0; i < 10 && !storage_exists(STORAGE_SD_MOUNT); i++) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        s_sd_mounted_app = storage_exists(STORAGE_SD_MOUNT);
    }

    if (s_sd_mounted_app) {
        storage_reconcile_trees(STORAGE_SD_PROJECTS, STORAGE_PROJECTS,
                                SD_MANIFEST_PATH, active_rel_path,
                                out_updated, out_added, out_active_changed);
        storage_mkdir_p(STORAGE_SD_BACKUPS);
    }

    ESP_LOGI(TAG, "Exited USB-C Mass Storage mode");
    return s_sd_mounted_app ? ESP_OK : ESP_FAIL;
}

bool storage_usb_msc_is_active(void)
{
    return s_usb_msc_active;
}

bool storage_usb_msc_host_attached(void)
{
    return s_usb_attached;
}

bool storage_usb_msc_host_ejected(void)
{
    return s_host_ejected;
}
