#include "storage_fs.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"

static const char *TAG = "storage_fs";
static bool s_mounted = false;

extern const uint8_t frankenstein_txt_start[] asm("_binary_Frankenstein_txt_start");
extern const uint8_t frankenstein_txt_end[]   asm("_binary_Frankenstein_txt_end");
extern const uint8_t cmd_type_lua_start[]     asm("_binary_CMD_type_lua_start");
extern const uint8_t cmd_type_lua_end[]       asm("_binary_CMD_type_lua_end");

esp_err_t storage_fs_init(void)
{
    if (s_mounted) {
        return ESP_OK;
    }

    esp_vfs_littlefs_conf_t conf = {
        .base_path = STORAGE_LFS_MOUNT,
        .partition_label = "storage",
        .format_if_mount_failed = true,
        .dont_mount = false,
    };

    esp_err_t err = esp_vfs_littlefs_register(&conf);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LittleFS mount failed: %s", esp_err_to_name(err));
        return err;
    }

    s_mounted = true;

    size_t total = 0, used = 0;
    if (storage_fs_info(&total, &used) == ESP_OK) {
        ESP_LOGI(TAG, "LittleFS mounted at %s (%u / %u KB used)",
                 STORAGE_LFS_MOUNT, (unsigned)(used / 1024), (unsigned)(total / 1024));
    }

    storage_mkdir_p(STORAGE_STATE_DIR);
    if (!storage_exists(STORAGE_PROJECTS)) {
        storage_mkdir_p(STORAGE_PROJECTS "/MyNovel");
        static const char starter[] =
            "Chapter 1\n\n";
        storage_write_atomic(STORAGE_PROJECTS "/MyNovel/chapter1.txt", starter, sizeof(starter) - 1);
        ESP_LOGI(TAG, "Created starter project at %s/MyNovel/chapter1.txt", STORAGE_PROJECTS);
    }

    const char *frank_path = STORAGE_PROJECTS "/Frankenstein/Frankenstein.txt";
    bool seed_frank = !storage_exists(STORAGE_PROJECTS "/Frankenstein");
    if (!seed_frank) {
        struct stat fst = {0};
        if (stat(frank_path, &fst) == 0 && fst.st_size == 447459) {
            seed_frank = true; /* Upgrade earlier browser-saved copy to clean pg84.txt */
        }
    }
    if (seed_frank) {
        size_t f_len = (size_t)(frankenstein_txt_end - frankenstein_txt_start);
        storage_mkdir_p(STORAGE_PROJECTS "/Frankenstein");
        ESP_LOGI(TAG, "Seeding sample project 'Frankenstein' (%u bytes)...", (unsigned)f_len);
        if (storage_write_atomic(frank_path, frankenstein_txt_start, f_len) == ESP_OK) {
            ESP_LOGI(TAG, "Seeded %s", frank_path);
        } else {
            ESP_LOGW(TAG, "Failed to seed Frankenstein.txt");
        }
    }

    const char *cmd_type_path = STORAGE_PROJECTS "/_lua/CMD_type.lua";
    if (!storage_exists(cmd_type_path)) {
        size_t ct_len = (size_t)(cmd_type_lua_end - cmd_type_lua_start);
        storage_mkdir_p(STORAGE_PROJECTS "/_lua");
        if (storage_write_atomic(cmd_type_path, cmd_type_lua_start, ct_len) == ESP_OK) {
            ESP_LOGI(TAG, "Seeded %s (%u bytes)", cmd_type_path, (unsigned)ct_len);
        }
    }

    return ESP_OK;
}

esp_err_t storage_fs_info(size_t *total_bytes, size_t *used_bytes)
{
    if (!s_mounted) {
        return ESP_ERR_INVALID_STATE;
    }
    return esp_littlefs_info("storage", total_bytes, used_bytes);
}

bool storage_exists(const char *path)
{
    if (path == NULL) {
        return false;
    }
    struct stat st;
    return stat(path, &st) == 0;
}

bool storage_is_dir(const char *path)
{
    if (path == NULL) {
        return false;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    return S_ISDIR(st.st_mode);
}

esp_err_t storage_mkdir_p(const char *path)
{
    if (path == NULL || path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }

    char tmp[256];
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(tmp, path, len + 1);

    if (len > 1 && tmp[len - 1] == '/') {
        tmp[len - 1] = '\0';
    }

    for (char *p = tmp + 1; *p != '\0'; p++) {
        if (*p == '/') {
            *p = '\0';
            if (strcmp(tmp, STORAGE_LFS_MOUNT) != 0 && strcmp(tmp, STORAGE_SD_MOUNT) != 0 && !storage_exists(tmp)) {
                if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                    return ESP_FAIL;
                }
            }
            *p = '/';
        }
    }

    if (strcmp(tmp, STORAGE_LFS_MOUNT) != 0 && strcmp(tmp, STORAGE_SD_MOUNT) != 0 && !storage_exists(tmp)) {
        if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

esp_err_t storage_write_atomic(const char *path, const void *data, size_t len)
{
    if (path == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }

    char tmp_path[272];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp_path)) {
        return ESP_ERR_INVALID_SIZE;
    }

    FILE *f = fopen(tmp_path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Failed to open %s for atomic write (errno=%d)", tmp_path, errno);
        return ESP_FAIL;
    }

    if (len > 0 && fwrite(data, 1, len, f) != len) {
        fclose(f);
        unlink(tmp_path);
        return ESP_FAIL;
    }

    if (fflush(f) != 0 || fsync(fileno(f)) != 0) {
        fclose(f);
        unlink(tmp_path);
        return ESP_FAIL;
    }
    fclose(f);

    if (rename(tmp_path, path) != 0) {
        if (errno == EEXIST && unlink(path) == 0 && rename(tmp_path, path) == 0) {
            return ESP_OK;
        }
        ESP_LOGE(TAG, "Atomic rename %s -> %s failed (errno=%d)", tmp_path, path, errno);
        unlink(tmp_path);
        return ESP_FAIL;
    }

    return ESP_OK;
}

esp_err_t storage_read_file(const char *path, char **out_buf, size_t *out_len)
{
    if (path == NULL || out_buf == NULL || out_len == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    struct stat st;
    if (stat(path, &st) != 0 || S_ISDIR(st.st_mode)) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t sz = (size_t)st.st_size;
    char *buf = (char *)heap_caps_malloc(sz + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        buf = (char *)malloc(sz + 1);
    }
    if (buf == NULL) {
        return ESP_ERR_NO_MEM;
    }

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        free(buf);
        return ESP_FAIL;
    }

    size_t read_total = 0;
    while (read_total < sz) {
        size_t r = fread(buf + read_total, 1, sz - read_total, f);
        if (r == 0) {
            break;
        }
        read_total += r;
    }
    fclose(f);

    buf[read_total] = '\0';
    *out_buf = buf;
    *out_len = read_total;
    return ESP_OK;
}

static int cmp_dir_entry(const void *a, const void *b)
{
    const storage_dir_entry_t *ea = (const storage_dir_entry_t *)a;
    const storage_dir_entry_t *eb = (const storage_dir_entry_t *)b;
    if (ea->is_dir != eb->is_dir) {
        return ea->is_dir ? -1 : 1;
    }
    return strcasecmp(ea->name, eb->name);
}

esp_err_t storage_list_dir(const char *dir_path, storage_dir_entry_t **out_entries, size_t *out_count)
{
    if (dir_path == NULL || out_entries == NULL || out_count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        return ESP_ERR_NOT_FOUND;
    }

    size_t cap = 16;
    size_t count = 0;
    storage_dir_entry_t *list = (storage_dir_entry_t *)malloc(cap * sizeof(storage_dir_entry_t));
    if (list == NULL) {
        closedir(dir);
        return ESP_ERR_NO_MEM;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        /* Hide internal .tmp files */
        size_t nlen = strlen(ent->d_name);
        if (nlen > 4 && strcmp(ent->d_name + nlen - 4, ".tmp") == 0) {
            continue;
        }

        if (count >= cap) {
            cap *= 2;
            storage_dir_entry_t *next = (storage_dir_entry_t *)realloc(list, cap * sizeof(storage_dir_entry_t));
            if (next == NULL) {
                free(list);
                closedir(dir);
                return ESP_ERR_NO_MEM;
            }
            list = next;
        }

        char full[512];
        snprintf(full, sizeof(full), "%.240s/%.255s", dir_path, ent->d_name);
        struct stat st = {0};
        stat(full, &st);

        storage_dir_entry_t *dst = &list[count++];
        memcpy(dst->name, ent->d_name, sizeof(dst->name) - 1);
        dst->name[sizeof(dst->name) - 1] = '\0';
        dst->is_dir = S_ISDIR(st.st_mode);
        dst->size = dst->is_dir ? 0 : (uint32_t)st.st_size;
    }
    closedir(dir);

    if (count > 1) {
        qsort(list, count, sizeof(storage_dir_entry_t), cmp_dir_entry);
    }

    *out_entries = list;
    *out_count = count;
    return ESP_OK;
}

void storage_free_dir_list(storage_dir_entry_t *entries)
{
    free(entries);
}

esp_err_t storage_remove(const char *path)
{
    if (path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (storage_is_dir(path)) {
        return (rmdir(path) == 0) ? ESP_OK : ESP_FAIL;
    }
    return (unlink(path) == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_remove_recursive(const char *path)
{
    if (path == NULL || path[0] == '\0' ||
        strcmp(path, STORAGE_LFS_MOUNT) == 0 ||
        strcmp(path, STORAGE_PROJECTS) == 0 ||
        strcmp(path, STORAGE_STATE_DIR) == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_exists(path)) {
        return ESP_ERR_NOT_FOUND;
    }
    if (!storage_is_dir(path)) {
        return (unlink(path) == 0) ? ESP_OK : ESP_FAIL;
    }

    while (true) {
        DIR *dir = opendir(path);
        if (dir == NULL) {
            return ESP_FAIL;
        }
        bool found_subdir = false;
        char subdir[512];
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char child[512];
            int n = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
            if (n <= 0 || (size_t)n >= sizeof(child)) {
                closedir(dir);
                return ESP_ERR_INVALID_SIZE;
            }
            if (storage_is_dir(child)) {
                memcpy(subdir, child, (size_t)n + 1);
                found_subdir = true;
                break;
            }
            if (unlink(child) != 0) {
                closedir(dir);
                return ESP_FAIL;
            }
        }
        closedir(dir);
        if (!found_subdir) {
            break;
        }
        esp_err_t err = storage_remove_recursive(subdir);
        if (err != ESP_OK) {
            return err;
        }
    }

    return (rmdir(path) == 0) ? ESP_OK : ESP_FAIL;
}

esp_err_t storage_rename(const char *old_path, const char *new_path)
{
    if (old_path == NULL || new_path == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return (rename(old_path, new_path) == 0) ? ESP_OK : ESP_FAIL;
}

uint32_t storage_crc32(uint32_t crc, const void *data, size_t len)
{
    if (data == NULL || len == 0) {
        return crc;
    }
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = ~crc;
    for (size_t i = 0; i < len; i++) {
        c ^= p[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = (uint32_t)(-(int32_t)(c & 1U));
            c = (c >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~c;
}

esp_err_t storage_file_crc32(const char *path, uint32_t *out_crc, size_t *out_size)
{
    if (path == NULL || out_crc == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    uint8_t buf[1024];
    uint32_t crc = 0;
    size_t total = 0;
    while (true) {
        size_t r = fread(buf, 1, sizeof(buf), f);
        if (r > 0) {
            crc = storage_crc32(crc, buf, r);
            total += r;
        }
        if (r < sizeof(buf)) {
            if (ferror(f)) {
                fclose(f);
                return ESP_FAIL;
            }
            break;
        }
    }
    fclose(f);
    *out_crc = crc;
    if (out_size != NULL) {
        *out_size = total;
    }
    return ESP_OK;
}
