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
#include "nvs.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"

static const char *TAG = "storage_sd";

#define COPY_CHUNK_SIZE     4096
#define MAX_IMPORT_BYTES    (4U * 1024U * 1024U)
#define IMPORT_LFS_HEADROOM (64U * 1024U)
#define SEQ_NVS_NAMESPACE   "deck"
#define SEQ_NVS_KEY         "sd_seq"

static const char SD_README_TEXT[] =
    "LuaWriterDeck MicroSD Card\n"
    "==========================\n\n"
    "import/   Drop .txt, .md, or .lua files here from your computer,\n"
    "          then use \"SD: Import from /sdcard/import\" in Preferences (Ctrl+P).\n"
    "export/   Concatenated project exports created by \"SD: Export Project\".\n"
    "mirror/   Non-destructive mirror of device projects (device -> SD).\n"
    "backups/  Timestamped rolling backups of your edits (device -> SD).\n\n"
    "Note: Changes made on your computer in mirror/ or backups/ are never\n"
    "synced back to the device automatically. Use import/ to add files.\n";

static sdmmc_card_t *s_card = NULL;
static tinyusb_msc_storage_handle_t s_msc_hdl = NULL;
static bool s_sd_mounted_app = false;
static bool s_usb_msc_active = false;
static volatile bool s_usb_attached = false;
static volatile bool s_host_ejected = false;
static portMUX_TYPE s_fmt_spinlock = portMUX_INITIALIZER_UNLOCKED;
static storage_sd_format_status_t s_fmt_status = {0};
static portMUX_TYPE s_seq_spinlock = portMUX_INITIALIZER_UNLOCKED;
static uint64_t s_seq_ram_fallback = 0;

static bool has_ext_ci(const char *name, const char *ext)
{
    if (name == NULL || ext == NULL) {
        return false;
    }
    const char *dot = strrchr(name, '.');
    return (dot != NULL && strcasecmp(dot, ext) == 0);
}

static bool is_importable_filename(const char *name)
{
    if (name == NULL || name[0] == '\0' || name[0] == '.') {
        return false;
    }
    if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL) {
        return false;
    }
    if (has_ext_ci(name, ".tmp")) {
        return false;
    }
    return has_ext_ci(name, ".txt") || has_ext_ci(name, ".md") || has_ext_ci(name, ".lua");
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
    storage_sd_ensure_layout();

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

esp_err_t storage_sd_ensure_layout(void)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    storage_mkdir_p(STORAGE_SD_MIRROR);
    storage_mkdir_p(STORAGE_SD_BACKUPS);
    storage_mkdir_p(STORAGE_SD_EXPORT);
    storage_mkdir_p(STORAGE_SD_IMPORT);
    if (!storage_exists(STORAGE_SD_README)) {
        storage_write_atomic(STORAGE_SD_README, SD_README_TEXT, sizeof(SD_README_TEXT) - 1);
    }
    return ESP_OK;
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
    snprintf(dst_dir, sizeof(dst_dir), "%.128s/%.128s", STORAGE_SD_MIRROR, project);
    snprintf(dst_path, sizeof(dst_path), "%.300s/%.240s", dst_dir, filename);

    if (!storage_exists(src_path) || storage_is_dir(src_path)) {
        return ESP_ERR_NOT_FOUND;
    }
    if (!files_differ(src_path, dst_path)) {
        return ESP_OK;
    }

    storage_sd_ensure_layout();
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

    storage_sd_ensure_layout();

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
        snprintf(sd_proj, sizeof(sd_proj), "%s/%s", STORAGE_SD_MIRROR, pent->d_name);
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

static uint64_t parse_digits_u64(const char *s, size_t len)
{
    if (s == NULL || len == 0) {
        return 0;
    }
    uint64_t val = 0;
    for (size_t i = 0; i < len; i++) {
        if (!isdigit((unsigned char)s[i])) {
            return 0;
        }
        val = val * 10ULL + (uint64_t)(s[i] - '0');
    }
    return val;
}

static void alloc_next_seq(uint64_t min_existing, char *out_str, size_t out_cap)
{
    uint64_t next = 0;
    nvs_handle_t h = 0;
    if (nvs_open(SEQ_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        uint64_t stored = 0;
        esp_err_t err = nvs_get_u64(h, SEQ_NVS_KEY, &stored);
        if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
            stored = 0;
        }
        uint64_t base = (stored > min_existing) ? stored : min_existing;
        next = base + 1ULL;
        if (nvs_set_u64(h, SEQ_NVS_KEY, next) == ESP_OK) {
            nvs_commit(h);
        }
        nvs_close(h);
    } else {
        portENTER_CRITICAL(&s_seq_spinlock);
        uint64_t base = (s_seq_ram_fallback > min_existing) ? s_seq_ram_fallback : min_existing;
        next = base + 1ULL;
        s_seq_ram_fallback = next;
        portEXIT_CRITICAL(&s_seq_spinlock);
    }

    if (out_str != NULL && out_cap > 0) {
        snprintf(out_str, out_cap, "%08llu", (unsigned long long)next);
    }
}

static uint64_t parse_snapshot_seq(const char *newest_path, const char *filename)
{
    if (newest_path == NULL || filename == NULL) {
        return 0;
    }
    const char *base = strrchr(newest_path, '/');
    base = (base != NULL) ? (base + 1) : newest_path;
    size_t flen = strlen(filename);
    size_t blen = strlen(base);
    if (blen <= flen + 5 || strncmp(base, filename, flen) != 0 || base[flen] != '.') {
        return 0;
    }
    const char *tag = base + flen + 1;
    const char *bak = strstr(tag, ".bak");
    if (bak == NULL || bak[4] != '\0') {
        return 0;
    }
    return parse_digits_u64(tag, (size_t)(bak - tag));
}

static void build_snapshot_path(const char *bak_dir, const char *filename,
                                const char *seq_str, char *out, size_t cap)
{
    snprintf(out, cap, "%.200s/%.160s.%.64s.bak", bak_dir, filename, seq_str);
    if (storage_exists(out)) {
        for (int s = 1; s < 10; s++) {
            snprintf(out, cap, "%.200s/%.160s.%.64s_%d.bak", bak_dir, filename, seq_str, s);
            if (!storage_exists(out)) {
                break;
            }
        }
    }
}

esp_err_t storage_sd_snapshot_file(const char *project, const char *filename, int max_keep)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || filename == NULL) {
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

    char seq_str[24];
    alloc_next_seq(parse_snapshot_seq(newest, filename), seq_str, sizeof(seq_str));

    char dst_path[768];
    build_snapshot_path(bak_dir, filename, seq_str, dst_path, sizeof(dst_path));

    err = copy_file_atomic(src_path, dst_path);
    if (err == ESP_OK) {
        prune_old_snapshots(bak_dir, filename, max_keep, NULL, NULL, 0);
        ESP_LOGI(TAG, "Snapshot saved: %s", dst_path);
    }
    return err;
}

esp_err_t storage_sd_snapshot_data(const char *project, const char *filename,
                                   const void *data, size_t len, int max_keep)
{
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || filename == NULL || (data == NULL && len > 0)) {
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

    char seq_str[24];
    alloc_next_seq(parse_snapshot_seq(newest, filename), seq_str, sizeof(seq_str));

    char dst_path[768];
    build_snapshot_path(bak_dir, filename, seq_str, dst_path, sizeof(dst_path));

    err = storage_write_atomic(dst_path, data, len);
    if (err == ESP_OK) {
        prune_old_snapshots(bak_dir, filename, max_keep, NULL, NULL, 0);
        ESP_LOGI(TAG, "Pre-delete snapshot saved: %s", dst_path);
    }
    return err;
}

/* ==================== Export & Import ==================== */

static void sanitize_token(const char *src, char *dst, size_t cap, const char *fallback)
{
    size_t j = 0;
    if (src != NULL) {
        for (size_t i = 0; src[i] != '\0' && j + 1 < cap; i++) {
            unsigned char c = (unsigned char)src[i];
            if (isalnum(c) || c == '_' || c == '-' || c == '.') {
                dst[j++] = (char)c;
            } else if (c == ' ') {
                dst[j++] = '_';
            }
        }
    }
    if (j == 0 && fallback != NULL) {
        strlcpy(dst, fallback, cap);
    } else {
        dst[j] = '\0';
    }
}

static void sanitize_import_filename(const char *src, char *dst, size_t cap, bool *out_is_lua)
{
    if (out_is_lua != NULL) {
        *out_is_lua = false;
    }
    const char *dot = (src != NULL) ? strrchr(src, '.') : NULL;
    char ext[8] = ".txt";
    size_t stem_len = (src != NULL) ? strlen(src) : 0;
    if (dot != NULL) {
        stem_len = (size_t)(dot - src);
        if (strcasecmp(dot, ".md") == 0) {
            strlcpy(ext, ".md", sizeof(ext));
        } else if (strcasecmp(dot, ".lua") == 0) {
            strlcpy(ext, ".lua", sizeof(ext));
            if (out_is_lua != NULL) {
                *out_is_lua = true;
            }
        }
    }

    char stem[64];
    size_t j = 0;
    for (size_t i = 0; i < stem_len && j + 1 < sizeof(stem); i++) {
        unsigned char c = (unsigned char)src[i];
        if (isalnum(c) || c == '_' || c == '-' || c == '.') {
            stem[j++] = (char)c;
        } else if (c == ' ') {
            stem[j++] = '_';
        }
    }
    while (j > 0 && stem[j - 1] == '.') {
        j--;
    }
    stem[j] = '\0';
    if (j == 0 || stem[0] == '.') {
        strlcpy(stem, "imported", sizeof(stem));
    }

    size_t max_stem = (cap > strlen(ext) + 1) ? (cap - strlen(ext) - 1) : 1;
    if (strlen(stem) > max_stem) {
        stem[max_stem] = '\0';
    }
    snprintf(dst, cap, "%s%s", stem, ext);
}

static uint64_t scan_export_max_seq(const char *clean_proj)
{
    DIR *dir = opendir(STORAGE_SD_EXPORT);
    if (dir == NULL) {
        return 0;
    }
    size_t plen = strlen(clean_proj);
    uint64_t max_seq = 0;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        size_t nlen = strlen(ent->d_name);
        if (nlen <= plen + 5) {
            continue;
        }
        if (strncmp(ent->d_name, clean_proj, plen) != 0 || ent->d_name[plen] != '_') {
            continue;
        }
        if (strcasecmp(ent->d_name + nlen - 4, ".txt") != 0) {
            continue;
        }
        const char *digits = ent->d_name + plen + 1;
        size_t dlen = nlen - plen - 5;
        uint64_t v = parse_digits_u64(digits, dlen);
        if (v > max_seq) {
            max_seq = v;
        }
    }
    closedir(dir);
    return max_seq;
}

esp_err_t storage_sd_export_project(const char *project, char *out_filename, size_t out_cap)
{
    if (out_filename != NULL && out_cap > 0) {
        out_filename[0] = '\0';
    }
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (project == NULL || !is_valid_project_dir(project) || strcmp(project, "_lua") == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    storage_sd_ensure_layout();

    char lfs_proj[512];
    snprintf(lfs_proj, sizeof(lfs_proj), "%s/%s", STORAGE_PROJECTS, project);
    if (!storage_is_dir(lfs_proj)) {
        return ESP_ERR_NOT_FOUND;
    }

    storage_dir_entry_t *entries = NULL;
    size_t count = 0;
    esp_err_t err = storage_list_dir(lfs_proj, &entries, &count);
    if (err != ESP_OK) {
        return err;
    }

    size_t file_count = 0;
    for (size_t i = 0; i < count; i++) {
        if (!entries[i].is_dir && entries[i].name[0] != '.') {
            file_count++;
        }
    }
    if (file_count == 0) {
        storage_free_dir_list(entries);
        return ESP_ERR_NOT_FOUND;
    }

    char clean_proj[64];
    sanitize_token(project, clean_proj, sizeof(clean_proj), "project");

    char seq_str[24];
    alloc_next_seq(scan_export_max_seq(clean_proj), seq_str, sizeof(seq_str));

    char exp_name[128];
    snprintf(exp_name, sizeof(exp_name), "%.56s_%.24s.txt", clean_proj, seq_str);

    char dst_path[512];
    char tmp_path[528];
    snprintf(dst_path, sizeof(dst_path), "%s/%s", STORAGE_SD_EXPORT, exp_name);
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dst_path);

    FILE *out = fopen(tmp_path, "wb");
    if (out == NULL) {
        storage_free_dir_list(entries);
        return ESP_FAIL;
    }

    uint8_t *buf = (uint8_t *)malloc(COPY_CHUNK_SIZE);
    if (buf == NULL) {
        fclose(out);
        unlink(tmp_path);
        storage_free_dir_list(entries);
        return ESP_ERR_NO_MEM;
    }

    size_t idx = 0;
    for (size_t i = 0; i < count && err == ESP_OK; i++) {
        if (entries[i].is_dir || entries[i].name[0] == '.') {
            continue;
        }
        char src_path[768];
        snprintf(src_path, sizeof(src_path), "%.300s/%.255s", lfs_proj, entries[i].name);

        if (file_count > 1) {
            if (idx > 0) {
                if (fprintf(out, "\n\n") < 0) {
                    err = ESP_FAIL;
                    break;
                }
            }
            if (fprintf(out, "=== %s ===\n\n", entries[i].name) < 0) {
                err = ESP_FAIL;
                break;
            }
        }

        FILE *in = fopen(src_path, "rb");
        if (in == NULL) {
            err = ESP_FAIL;
            break;
        }

        int last_byte = '\n';
        bool any_bytes = false;
        while (true) {
            size_t r = fread(buf, 1, COPY_CHUNK_SIZE, in);
            if (r > 0) {
                any_bytes = true;
                last_byte = buf[r - 1];
                if (fwrite(buf, 1, r, out) != r) {
                    err = ESP_FAIL;
                    break;
                }
            }
            if (r < COPY_CHUNK_SIZE) {
                if (ferror(in)) {
                    err = ESP_FAIL;
                }
                break;
            }
        }
        fclose(in);

        if (err == ESP_OK && file_count > 1 && any_bytes && last_byte != '\n') {
            if (fputc('\n', out) == EOF) {
                err = ESP_FAIL;
            }
        }
        idx++;
    }

    free(buf);
    storage_free_dir_list(entries);

    if (err == ESP_OK && (fflush(out) != 0 || fsync(fileno(out)) != 0)) {
        err = ESP_FAIL;
    }
    fclose(out);

    if (err != ESP_OK) {
        unlink(tmp_path);
        return err;
    }

    if (rename(tmp_path, dst_path) != 0) {
        if (!(errno == EEXIST && unlink(dst_path) == 0 && rename(tmp_path, dst_path) == 0)) {
            unlink(tmp_path);
            return ESP_FAIL;
        }
    }

    if (out_filename != NULL && out_cap > 0) {
        strlcpy(out_filename, exp_name, out_cap);
    }
    ESP_LOGI(TAG, "Exported %s (%u files) -> %s", project, (unsigned)file_count, dst_path);
    return ESP_OK;
}

esp_err_t storage_sd_list_import(storage_dir_entry_t **out_entries, size_t *out_count, size_t *out_skipped)
{
    if (out_entries != NULL) *out_entries = NULL;
    if (out_count != NULL) *out_count = 0;
    if (out_skipped != NULL) *out_skipped = 0;
    if (out_entries == NULL || out_count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }

    storage_sd_ensure_layout();

    storage_dir_entry_t *raw = NULL;
    size_t raw_count = 0;
    esp_err_t err = storage_list_dir(STORAGE_SD_IMPORT, &raw, &raw_count);
    if (err == ESP_ERR_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t keep = 0;
    size_t skipped = 0;
    for (size_t i = 0; i < raw_count; i++) {
        if (!raw[i].is_dir && is_importable_filename(raw[i].name)) {
            if (keep != i) {
                raw[keep] = raw[i];
            }
            keep++;
        } else if (!(raw[i].is_dir && strcasecmp(raw[i].name, "imported") == 0) &&
                   raw[i].name[0] != '.') {
            skipped++;
        }
    }

    if (keep == 0) {
        storage_free_dir_list(raw);
        raw = NULL;
    }

    *out_entries = raw;
    *out_count = keep;
    if (out_skipped != NULL) {
        *out_skipped = skipped;
    }
    return ESP_OK;
}

esp_err_t storage_sd_import_file(const char *sd_filename, const char *target_project,
                                 storage_sd_import_mode_t collision_mode,
                                 char *out_proj, size_t out_proj_cap,
                                 char *out_dest_name, size_t out_name_cap)
{
    if (out_proj != NULL && out_proj_cap > 0) out_proj[0] = '\0';
    if (out_dest_name != NULL && out_name_cap > 0) out_dest_name[0] = '\0';

    if (!storage_sd_is_mounted()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!is_importable_filename(sd_filename)) {
        return ESP_ERR_INVALID_ARG;
    }

    storage_sd_ensure_layout();

    char src_path[512];
    snprintf(src_path, sizeof(src_path), "%s/%.255s", STORAGE_SD_IMPORT, sd_filename);

    struct stat st = {0};
    if (stat(src_path, &st) != 0 || S_ISDIR(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }
    if ((uint64_t)st.st_size > MAX_IMPORT_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t lfs_total = 0, lfs_used = 0;
    if (storage_fs_info(&lfs_total, &lfs_used) == ESP_OK) {
        size_t lfs_free = (lfs_total > lfs_used) ? (lfs_total - lfs_used) : 0;
        if ((size_t)st.st_size + IMPORT_LFS_HEADROOM > lfs_free) {
            return ESP_ERR_NO_MEM;
        }
    }

    bool is_lua = false;
    char base_name[68];
    sanitize_import_filename(sd_filename, base_name, sizeof(base_name), &is_lua);

    char proj[64];
    if (is_lua) {
        strlcpy(proj, "_lua", sizeof(proj));
    } else if (target_project != NULL && is_valid_project_dir(target_project) &&
               strcmp(target_project, "_lua") != 0) {
        sanitize_token(target_project, proj, sizeof(proj), "Imported");
    } else {
        strlcpy(proj, "Imported", sizeof(proj));
    }

    char lfs_proj[256];
    snprintf(lfs_proj, sizeof(lfs_proj), "%s/%s", STORAGE_PROJECTS, proj);

    char dest_name[80];
    strlcpy(dest_name, base_name, sizeof(dest_name));

    char dst_path[512];
    snprintf(dst_path, sizeof(dst_path), "%s/%s", lfs_proj, dest_name);

    if (storage_exists(dst_path)) {
        if (collision_mode == STORAGE_SD_IMPORT_FAIL_IF_EXISTS) {
            return ESP_ERR_INVALID_RESPONSE;
        }
        if (collision_mode == STORAGE_SD_IMPORT_KEEP_BOTH) {
            const char *dot = strrchr(base_name, '.');
            const char *ext = dot ? dot : ".txt";
            size_t stem_len = dot ? (size_t)(dot - base_name) : strlen(base_name);
            char stem[64];
            if (stem_len >= sizeof(stem)) stem_len = sizeof(stem) - 1;
            memcpy(stem, base_name, stem_len);
            stem[stem_len] = '\0';

            bool found_slot = false;
            for (int n = 1; n < 1000; n++) {
                snprintf(dest_name, sizeof(dest_name), "%.48s_%d%s", stem, n, ext);
                snprintf(dst_path, sizeof(dst_path), "%s/%s", lfs_proj, dest_name);
                if (!storage_exists(dst_path)) {
                    found_slot = true;
                    break;
                }
            }
            if (!found_slot) {
                return ESP_FAIL;
            }
        }
    }

    esp_err_t err = storage_mkdir_p(lfs_proj);
    if (err != ESP_OK) {
        return err;
    }

    err = copy_file_atomic(src_path, dst_path);
    if (err != ESP_OK) {
        return err;
    }

    /* Move imported file out of /sdcard/import/ into /sdcard/import/imported/ */
    if (storage_mkdir_p(STORAGE_SD_IMPORTED) == ESP_OK) {
        char archived_path[528];
        snprintf(archived_path, sizeof(archived_path), "%s/%.255s", STORAGE_SD_IMPORTED, sd_filename);
        if (rename(src_path, archived_path) != 0 && errno == EEXIST) {
            unlink(archived_path);
            rename(src_path, archived_path);
        }
    }

    storage_sd_mirror_file(proj, dest_name);

    if (out_proj != NULL && out_proj_cap > 0) {
        strlcpy(out_proj, proj, out_proj_cap);
    }
    if (out_dest_name != NULL && out_name_cap > 0) {
        strlcpy(out_dest_name, dest_name, out_name_cap);
    }
    ESP_LOGI(TAG, "Imported %s -> %s/%s", sd_filename, proj, dest_name);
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

    storage_sd_ensure_layout();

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

esp_err_t storage_usb_msc_exit(void)
{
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
        storage_sd_ensure_layout();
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
