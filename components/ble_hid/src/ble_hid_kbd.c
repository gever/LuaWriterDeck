#include "ble_hid_kbd.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_bt.h"
#include "esp_hid_common.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_att.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#define BLE_HID_SVC_UUID           0x1812
#define BLE_HID_CHR_REPORT_MAP     0x2A4B
#define BLE_HID_CHR_REPORT         0x2A4D
#define BLE_HID_CHR_PROTOCOL_MODE  0x2A4E
#define BLE_HID_CHR_BOOT_KBD_IN    0x2A22
#define BLE_GATT_DSC_CCCD          0x2902
#define BLE_HID_DSC_REPORT_REF     0x2908

#define BLE_APPEARANCE_HID         0x03C0
#define BLE_APPEARANCE_KBD         0x03C1

#define MAX_BONDS_CHECK            8
#define MAX_HID_REPORTS            8

static const char *TAG = "ble_hid";

void ble_store_config_init(void);

typedef enum {
    CMD_SCAN_CONNECT = 1,
    CMD_AUTO_RECONNECT,
    CMD_FORGET_BONDS,
} ble_cmd_type_t;

typedef struct {
    ble_cmd_type_t type;
    uint32_t param;
} ble_cmd_t;

typedef struct {
    bool found;
    ble_addr_t addr;
    uint16_t appearance;
    int8_t rssi;
    char name[64];
} scan_candidate_t;

typedef struct {
    uint16_t def_handle;
    uint16_t val_handle;
    uint16_t end_handle;
    uint8_t properties;
    uint16_t uuid16;
    uint16_t ccc_handle;
    uint16_t rpt_ref_handle;
    uint8_t report_id;
    uint8_t report_type;
    bool is_keyboard;
    bool subscribed;
} hid_report_info_t;

typedef struct {
    bool valid;
    ble_addr_t addr;
    char name[64];
    uint8_t kbd_report_ids[MAX_HID_REPORTS];
    size_t num_kbd_ids;
} cached_kbd_map_t;

static ble_hid_key_cb_t s_key_cb = NULL;
static ble_hid_state_cb_t s_state_cb = NULL;
static void *s_cb_ctx = NULL;

static QueueHandle_t s_cmd_queue = NULL;
static SemaphoreHandle_t s_scan_done_sem = NULL;
static SemaphoreHandle_t s_op_sem = NULL;
static SemaphoreHandle_t s_enc_sem = NULL;
static SemaphoreHandle_t s_state_mux = NULL;

static ble_hid_status_t s_status = {.state = BLE_HID_STATE_IDLE};
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint8_t s_prev_keys[6] = {0};

static scan_candidate_t s_best_candidate;
static ble_addr_t s_bonded_peers[MAX_BONDS_CHECK];
static int s_num_bonded = 0;
static volatile bool s_match_bonded_only = false;
static volatile bool s_auto_reconnect = true;
static volatile bool s_abort_watch = false;

static cached_kbd_map_t s_cached_map = {0};

/* GATT discovery working state (single active connection at a time) */
static int s_op_status = 0;
static uint16_t s_hid_svc_start = 0;
static uint16_t s_hid_svc_end = 0;
static uint16_t s_report_map_handle = 0;
static uint16_t s_protocol_mode_handle = 0;

static hid_report_info_t s_reports[MAX_HID_REPORTS];
static size_t s_num_reports = 0;
static size_t s_cur_report_idx = 0;
static bool s_pending_end_fix = false;

static uint8_t *s_read_buf = NULL;
static size_t s_read_len = 0;

static void notify_state(ble_hid_state_t state, const char *name, const uint8_t *bda)
{
    ble_hid_status_t snap;
    xSemaphoreTake(s_state_mux, portMAX_DELAY);
    s_status.state = state;
    if (name != NULL) {
        snprintf(s_status.device_name, sizeof(s_status.device_name), "%s", name);
    } else if (state == BLE_HID_STATE_DISCONNECTED || state == BLE_HID_STATE_IDLE) {
        s_status.device_name[0] = '\0';
    }
    if (bda != NULL) {
        snprintf(s_status.device_addr, sizeof(s_status.device_addr),
                 "%02X:%02X:%02X:%02X:%02X:%02X",
                 bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
    } else if (state == BLE_HID_STATE_DISCONNECTED || state == BLE_HID_STATE_IDLE) {
        s_status.device_addr[0] = '\0';
    }
    snap = s_status;
    xSemaphoreGive(s_state_mux);

    if (s_state_cb != NULL) {
        s_state_cb(&snap, s_cb_ctx);
    }
}

static bool is_bonded_peer(const ble_addr_t *addr)
{
    for (int i = 0; i < s_num_bonded; i++) {
        if (memcmp(s_bonded_peers[i].val, addr->val, 6) == 0) {
            return true;
        }
    }
    return false;
}

static void handle_disc_result(const struct ble_gap_disc_desc *disc)
{
    bool bonded = is_bonded_peer(&disc->addr);
    if (s_match_bonded_only && !bonded) {
        return;
    }

    struct ble_hs_adv_fields fields;
    if (ble_hs_adv_parse_fields(&fields, disc->data, disc->length_data) != 0) {
        if (!bonded) {
            return;
        }
        memset(&fields, 0, sizeof(fields));
    }

    bool has_hid_uuid = false;
    for (int i = 0; i < fields.num_uuids16; i++) {
        if (ble_uuid_u16(&fields.uuids16[i].u) == BLE_HID_SVC_UUID) {
            has_hid_uuid = true;
            break;
        }
    }

    uint16_t appearance = fields.appearance_is_present ? fields.appearance : 0;
    bool is_hid_appearance = (appearance == BLE_APPEARANCE_KBD || appearance == BLE_APPEARANCE_HID);

    if (!s_match_bonded_only && !has_hid_uuid && !is_hid_appearance && !bonded) {
        return;
    }

    char name[64] = {0};
    if (fields.name != NULL && fields.name_len > 0) {
        size_t copy_len = fields.name_len < sizeof(name) - 1 ? fields.name_len : sizeof(name) - 1;
        memcpy(name, fields.name, copy_len);
        name[copy_len] = '\0';
    } else if (bonded && s_cached_map.valid &&
               memcmp(s_cached_map.addr.val, disc->addr.val, 6) == 0 &&
               s_cached_map.name[0] != '\0') {
        snprintf(name, sizeof(name), "%s", s_cached_map.name);
    }

    int score = disc->rssi;
    if (appearance == BLE_APPEARANCE_KBD) {
        score += 30;
    }
    if (bonded) {
        score += 20;
    }
    int best_score = s_best_candidate.rssi +
                     (s_best_candidate.appearance == BLE_APPEARANCE_KBD ? 30 : 0);

    if (!s_best_candidate.found || score > best_score) {
        s_best_candidate.found = true;
        s_best_candidate.addr = disc->addr;
        s_best_candidate.appearance = appearance;
        s_best_candidate.rssi = disc->rssi;
        snprintf(s_best_candidate.name, sizeof(s_best_candidate.name), "%s",
                 name[0] ? name : "BLE Keyboard");
        ESP_LOGI(TAG, "HID candidate: %s (%02x:%02x:%02x:%02x:%02x:%02x) rssi=%d app=0x%04x",
                 s_best_candidate.name,
                 disc->addr.val[0], disc->addr.val[1], disc->addr.val[2],
                 disc->addr.val[3], disc->addr.val[4], disc->addr.val[5],
                 disc->rssi, appearance);
    }

    /* Fast reconnect: wake worker immediately as soon as a bonded peer is heard */
    if (s_match_bonded_only && bonded) {
        xSemaphoreGive(s_scan_done_sem);
    }
}

static void process_keyboard_report(const uint8_t *data, uint16_t len)
{
    if (data == NULL || len < 7 || len > 10) {
        return;
    }

    uint8_t modifiers = data[0];
    const uint8_t *keys = (len >= 8) ? &data[2] : &data[1];
    size_t key_slots = (len >= 8) ? 6 : (len - 1);
    if (key_slots > 6) {
        key_slots = 6;
    }

    for (size_t i = 0; i < 6; i++) {
        uint8_t prev = s_prev_keys[i];
        if (prev == 0 || prev == 0x01) {
            continue;
        }
        bool still_down = false;
        for (size_t j = 0; j < key_slots; j++) {
            if (keys[j] == prev) {
                still_down = true;
                break;
            }
        }
        if (!still_down && s_key_cb != NULL) {
            ble_hid_key_event_t evt;
            ble_hid_translate_usage(prev, modifiers, false, &evt);
            s_key_cb(&evt, s_cb_ctx);
        }
    }

    for (size_t j = 0; j < key_slots; j++) {
        uint8_t cur = keys[j];
        if (cur == 0 || cur == 0x01) {
            continue;
        }
        bool was_down = false;
        for (size_t i = 0; i < 6; i++) {
            if (s_prev_keys[i] == cur) {
                was_down = true;
                break;
            }
        }
        if (!was_down && s_key_cb != NULL) {
            ble_hid_key_event_t evt;
            ble_hid_translate_usage(cur, modifiers, true, &evt);
            s_key_cb(&evt, s_cb_ctx);
        }
    }

    memset(s_prev_keys, 0, sizeof(s_prev_keys));
    memcpy(s_prev_keys, keys, key_slots);
}

static int nimble_gap_event(struct ble_gap_event *event, void *arg)
{
    struct ble_gap_conn_desc desc;

    switch (event->type) {
    case BLE_GAP_EVENT_DISC:
        handle_disc_result(&event->disc);
        return 0;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        xSemaphoreGive(s_scan_done_sem);
        return 0;

    case BLE_GAP_EVENT_CONNECT:
        ESP_LOGI(TAG, "GAP connect status=%d handle=%u",
                 event->connect.status, event->connect.conn_handle);
        if (event->connect.status == 0) {
            s_conn_handle = event->connect.conn_handle;
            s_op_status = 0;
        } else {
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_op_status = event->connect.status;
        }
        xSemaphoreGive(s_op_sem);
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "GAP disconnect reason=%d", event->disconnect.reason);
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        memset(s_prev_keys, 0, sizeof(s_prev_keys));
        s_op_status = BLE_HS_ENOTCONN;
        xSemaphoreGive(s_op_sem);
        xSemaphoreGive(s_enc_sem);
        notify_state(BLE_HID_STATE_DISCONNECTED, NULL, NULL);
        if (s_auto_reconnect && s_cmd_queue != NULL) {
            ble_cmd_t cmd = {.type = CMD_AUTO_RECONNECT, .param = 10};
            xQueueSend(s_cmd_queue, &cmd, 0);
        }
        return 0;

    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "Encryption change status=%d", event->enc_change.status);
        s_op_status = event->enc_change.status;
        xSemaphoreGive(s_enc_sem);
        return 0;

    case BLE_GAP_EVENT_NOTIFY_RX: {
        uint16_t attr_h = event->notify_rx.attr_handle;
        uint16_t pkt_len = OS_MBUF_PKTLEN(event->notify_rx.om);
        for (size_t i = 0; i < s_num_reports; i++) {
            if (s_reports[i].subscribed && s_reports[i].val_handle == attr_h) {
                uint8_t buf[32];
                if (pkt_len > 0 && pkt_len <= sizeof(buf)) {
                    ble_hs_mbuf_to_flat(event->notify_rx.om, buf, pkt_len, NULL);
                    process_keyboard_report(buf, pkt_len);
                }
                break;
            }
        }
        return 0;
    }

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        struct ble_sm_io pkey = {0};
        pkey.action = event->passkey.params.action;
        if (pkey.action == BLE_SM_IOACT_DISP) {
            pkey.passkey = 123456;
            char msg[48];
            snprintf(msg, sizeof(msg), "PIN: %06" PRIu32 " + Enter", pkey.passkey);
            ESP_LOGI(TAG, "Passkey display: %s", msg);
            notify_state(BLE_HID_STATE_CONNECTING, msg, NULL);
            ble_sm_inject_io(event->passkey.conn_handle, &pkey);
        } else if (pkey.action == BLE_SM_IOACT_NUMCMP) {
            pkey.numcmp_accept = 1;
            ble_sm_inject_io(event->passkey.conn_handle, &pkey);
        } else if (pkey.action == BLE_SM_IOACT_INPUT) {
            pkey.passkey = 123456;
            ble_sm_inject_io(event->passkey.conn_handle, &pkey);
        }
        return 0;
    }

    default:
        return 0;
    }
}

/* ==================== GATT Discovery Callbacks ==================== */

static int on_svc_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       const struct ble_gatt_svc *service, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (error->status == 0 && service != NULL) {
        s_hid_svc_start = service->start_handle;
        s_hid_svc_end = service->end_handle;
    } else {
        s_op_status = (error->status == BLE_HS_EDONE) ? 0 : error->status;
        xSemaphoreGive(s_op_sem);
    }
    return 0;
}

static int on_chr_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       const struct ble_gatt_chr *chr, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (error->status == 0 && chr != NULL) {
        if (s_pending_end_fix && s_num_reports > 0 && chr->def_handle > s_reports[s_num_reports - 1].val_handle) {
            s_reports[s_num_reports - 1].end_handle = chr->def_handle - 1;
            s_pending_end_fix = false;
        }
        uint16_t u16 = ble_uuid_u16(&chr->uuid.u);
        if (u16 == BLE_HID_CHR_REPORT_MAP) {
            s_report_map_handle = chr->val_handle;
        } else if (u16 == BLE_HID_CHR_PROTOCOL_MODE) {
            s_protocol_mode_handle = chr->val_handle;
        } else if ((u16 == BLE_HID_CHR_REPORT || u16 == BLE_HID_CHR_BOOT_KBD_IN) &&
                   (chr->properties & BLE_GATT_CHR_PROP_NOTIFY) != 0 &&
                   s_num_reports < MAX_HID_REPORTS) {
            hid_report_info_t *r = &s_reports[s_num_reports++];
            memset(r, 0, sizeof(*r));
            r->def_handle = chr->def_handle;
            r->val_handle = chr->val_handle;
            r->end_handle = s_hid_svc_end;
            r->properties = chr->properties;
            r->uuid16 = u16;
            r->is_keyboard = (u16 == BLE_HID_CHR_BOOT_KBD_IN);
            s_pending_end_fix = true;
        }
    } else {
        s_pending_end_fix = false;
        s_op_status = (error->status == BLE_HS_EDONE) ? 0 : error->status;
        xSemaphoreGive(s_op_sem);
    }
    return 0;
}

static int on_dsc_disc(uint16_t conn_handle, const struct ble_gatt_error *error,
                       uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc, void *arg)
{
    (void)conn_handle;
    (void)chr_val_handle;
    (void)arg;
    if (error->status == 0 && dsc != NULL) {
        if (s_cur_report_idx < s_num_reports) {
            uint16_t u16 = ble_uuid_u16(&dsc->uuid.u);
            if (u16 == BLE_GATT_DSC_CCCD) {
                s_reports[s_cur_report_idx].ccc_handle = dsc->handle;
            } else if (u16 == BLE_HID_DSC_REPORT_REF) {
                s_reports[s_cur_report_idx].rpt_ref_handle = dsc->handle;
            }
        }
    } else {
        s_op_status = (error->status == BLE_HS_EDONE) ? 0 : error->status;
        xSemaphoreGive(s_op_sem);
    }
    return 0;
}

static int on_read_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                      struct ble_gatt_attr *attr, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (error->status == 0 && attr != NULL && attr->om != NULL) {
        uint16_t chunk = OS_MBUF_PKTLEN(attr->om);
        uint8_t *next = (uint8_t *)realloc(s_read_buf, s_read_len + chunk + 1);
        if (next != NULL) {
            s_read_buf = next;
            ble_hs_mbuf_to_flat(attr->om, s_read_buf + s_read_len, chunk, NULL);
            s_read_len += chunk;
            s_read_buf[s_read_len] = '\0';
        }
        return 0;
    }

    s_op_status = (error->status == BLE_HS_EDONE) ? 0 : error->status;
    xSemaphoreGive(s_op_sem);
    return 0;
}

static int on_read_single_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg)
{
    (void)conn_handle;
    (void)arg;
    if (error->status == 0 && attr != NULL && attr->om != NULL) {
        uint16_t len = OS_MBUF_PKTLEN(attr->om);
        s_read_buf = (uint8_t *)malloc(len + 1);
        if (s_read_buf != NULL) {
            ble_hs_mbuf_to_flat(attr->om, s_read_buf, len, NULL);
            s_read_len = len;
            s_read_buf[len] = '\0';
        }
        s_op_status = 0;
    } else {
        s_op_status = error->status;
    }
    xSemaphoreGive(s_op_sem);
    return 0;
}

static int on_write_cb(uint16_t conn_handle, const struct ble_gatt_error *error,
                       struct ble_gatt_attr *attr, void *arg)
{
    (void)conn_handle;
    (void)attr;
    (void)arg;
    s_op_status = error->status;
    xSemaphoreGive(s_op_sem);
    return 0;
}

static void reset_read_buf(void)
{
    free(s_read_buf);
    s_read_buf = NULL;
    s_read_len = 0;
}

static bool report_id_in_cache(uint8_t report_id)
{
    for (size_t i = 0; i < s_cached_map.num_kbd_ids; i++) {
        if (s_cached_map.kbd_report_ids[i] == report_id) {
            return true;
        }
    }
    return false;
}

static bool connect_and_subscribe(const scan_candidate_t *cand)
{
    uint8_t own_addr_type = 0;
    if (ble_hs_id_infer_auto(0, &own_addr_type) != 0) {
        return false;
    }

    notify_state(BLE_HID_STATE_CONNECTING, cand->name, cand->addr.val);

    xSemaphoreTake(s_op_sem, 0);
    xSemaphoreTake(s_enc_sem, 0);

    int rc = ble_gap_connect(own_addr_type, &cand->addr, 10000, NULL, nimble_gap_event, NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gap_connect failed: %d", rc);
        return false;
    }

    if (xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(11000)) != pdTRUE ||
        s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        ESP_LOGW(TAG, "Connection timed out or failed");
        return false;
    }

    rc = ble_gap_security_initiate(s_conn_handle);
    if (rc == 0) {
        if (xSemaphoreTake(s_enc_sem, pdMS_TO_TICKS(12000)) != pdTRUE) {
            ESP_LOGW(TAG, "Security negotiation timed out; continuing");
        } else if (s_op_status != 0) {
            ESP_LOGW(TAG, "Security encryption status=%d", s_op_status);
        }
    } else {
        ESP_LOGW(TAG, "ble_gap_security_initiate rc=%d", rc);
    }

    if (s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        return false;
    }

    ble_att_set_preferred_mtu(247);
    ble_gattc_exchange_mtu(s_conn_handle, NULL, NULL);
    vTaskDelay(pdMS_TO_TICKS(80));

    s_hid_svc_start = 0;
    s_hid_svc_end = 0;
    s_report_map_handle = 0;
    s_protocol_mode_handle = 0;
    s_num_reports = 0;
    s_pending_end_fix = false;
    memset(s_reports, 0, sizeof(s_reports));

    xSemaphoreTake(s_op_sem, 0);
    rc = ble_gattc_disc_svc_by_uuid(s_conn_handle, BLE_UUID16_DECLARE(BLE_HID_SVC_UUID),
                                    on_svc_disc, NULL);
    if (rc != 0 || xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(5000)) != pdTRUE || s_hid_svc_start == 0) {
        ESP_LOGW(TAG, "HID service 0x1812 not found (rc=%d)", rc);
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return false;
    }

    xSemaphoreTake(s_op_sem, 0);
    rc = ble_gattc_disc_all_chrs(s_conn_handle, s_hid_svc_start, s_hid_svc_end, on_chr_disc, NULL);
    if (rc != 0 || xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(5000)) != pdTRUE || s_num_reports == 0) {
        ESP_LOGW(TAG, "No notifiable HID reports found (rc=%d, count=%u)", rc, (unsigned)s_num_reports);
        ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        return false;
    }

    bool use_cached_map = s_cached_map.valid &&
                          (memcmp(s_cached_map.addr.val, cand->addr.val, 6) == 0);

    esp_hid_report_map_t *parsed_map = NULL;
    if (!use_cached_map && s_report_map_handle != 0) {
        reset_read_buf();
        xSemaphoreTake(s_op_sem, 0);
        if (ble_gattc_read_long(s_conn_handle, s_report_map_handle, 0, on_read_cb, NULL) == 0 &&
            xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(8000)) == pdTRUE &&
            s_op_status == 0 && s_read_buf != NULL && s_read_len > 0) {
            parsed_map = esp_hid_parse_report_map(s_read_buf, s_read_len);
            ESP_LOGI(TAG, "Parsed HID report map (%u bytes, %u reports)",
                     (unsigned)s_read_len, parsed_map ? parsed_map->reports_len : 0);
            if (parsed_map != NULL) {
                memset(&s_cached_map, 0, sizeof(s_cached_map));
                s_cached_map.addr = cand->addr;
                snprintf(s_cached_map.name, sizeof(s_cached_map.name), "%s", cand->name);
                for (uint8_t m = 0; m < parsed_map->reports_len; m++) {
                    esp_hid_report_item_t *item = &parsed_map->reports[m];
                    if (item->report_type == ESP_HID_REPORT_TYPE_INPUT &&
                        item->usage == ESP_HID_USAGE_KEYBOARD &&
                        s_cached_map.num_kbd_ids < MAX_HID_REPORTS &&
                        !report_id_in_cache(item->report_id)) {
                        s_cached_map.kbd_report_ids[s_cached_map.num_kbd_ids++] = item->report_id;
                    }
                }
                s_cached_map.valid = (s_cached_map.num_kbd_ids > 0);
                use_cached_map = s_cached_map.valid;
            }
        }
        reset_read_buf();
    }

    if (s_protocol_mode_handle != 0) {
        uint8_t mode = 1;
        xSemaphoreTake(s_op_sem, 0);
        if (ble_gattc_write_flat(s_conn_handle, s_protocol_mode_handle, &mode, 1, on_write_cb, NULL) == 0) {
            xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(2000));
        }
    }

    size_t subscribed_count = 0;
    for (size_t i = 0; i < s_num_reports && s_conn_handle != BLE_HS_CONN_HANDLE_NONE; i++) {
        s_cur_report_idx = i;
        if (s_reports[i].val_handle < s_reports[i].end_handle) {
            xSemaphoreTake(s_op_sem, 0);
            if (ble_gattc_disc_all_dscs(s_conn_handle, s_reports[i].val_handle,
                                        s_reports[i].end_handle, on_dsc_disc, NULL) == 0) {
                xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(3000));
            }
        }

        if (s_reports[i].rpt_ref_handle != 0) {
            reset_read_buf();
            xSemaphoreTake(s_op_sem, 0);
            if (ble_gattc_read(s_conn_handle, s_reports[i].rpt_ref_handle, on_read_single_cb, NULL) == 0 &&
                xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(3000)) == pdTRUE &&
                s_op_status == 0 && s_read_buf != NULL && s_read_len >= 2) {
                s_reports[i].report_id = s_read_buf[0];
                s_reports[i].report_type = s_read_buf[1];
            }
            reset_read_buf();
        }

        if (s_reports[i].uuid16 == BLE_HID_CHR_REPORT) {
            if (use_cached_map) {
                if (s_reports[i].report_type == ESP_HID_REPORT_TYPE_INPUT &&
                    report_id_in_cache(s_reports[i].report_id)) {
                    s_reports[i].is_keyboard = true;
                }
            } else if (s_reports[i].report_type == 0 || s_reports[i].report_type == 1) {
                s_reports[i].is_keyboard = true;
            }
        }

        if (s_reports[i].is_keyboard && s_reports[i].ccc_handle != 0) {
            uint8_t ccc[2] = {0x01, 0x00};
            xSemaphoreTake(s_op_sem, 0);
            if (ble_gattc_write_flat(s_conn_handle, s_reports[i].ccc_handle, ccc, sizeof(ccc),
                                     on_write_cb, NULL) == 0 &&
                xSemaphoreTake(s_op_sem, pdMS_TO_TICKS(3000)) == pdTRUE &&
                s_op_status == 0) {
                s_reports[i].subscribed = true;
                subscribed_count++;
                ESP_LOGI(TAG, "Subscribed keyboard report id=%u val_handle=%u",
                         s_reports[i].report_id, s_reports[i].val_handle);
            } else {
                ESP_LOGW(TAG, "Failed CCCD subscribe handle=%u status=%d",
                         s_reports[i].ccc_handle, s_op_status);
            }
        }
    }

    if (parsed_map != NULL) {
        esp_hid_free_report_map(parsed_map);
    }

    if (subscribed_count == 0 || s_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        ESP_LOGW(TAG, "No keyboard input reports subscribed");
        if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
        return false;
    }

    s_auto_reconnect = true;
    notify_state(BLE_HID_STATE_CONNECTED, cand->name, cand->addr.val);
    return true;
}

static bool scan_once(uint32_t duration_sec, bool bonded_only, bool quiet)
{
    if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        return true;
    }

    uint8_t own_addr_type = 0;
    if (ble_hs_id_infer_auto(0, &own_addr_type) != 0) {
        return false;
    }

    s_num_bonded = 0;
    ble_store_util_bonded_peers(s_bonded_peers, &s_num_bonded, MAX_BONDS_CHECK);
    if (bonded_only && s_num_bonded == 0) {
        return false;
    }

    s_match_bonded_only = bonded_only;
    s_abort_watch = false;
    memset(&s_best_candidate, 0, sizeof(s_best_candidate));
    xSemaphoreTake(s_scan_done_sem, 0);

    if (!quiet) {
        notify_state(BLE_HID_STATE_SCANNING, bonded_only ? "Reconnecting..." : "Scanning...", NULL);
    }

    struct ble_gap_disc_params disc = {
        .filter_duplicates = bonded_only ? 0 : 1,
        .passive = bonded_only ? 1 : 0,
        .itvl = bonded_only ? 0x60 : 0x50,
        .window = 0x30,
    };

    int rc = ble_gap_disc(own_addr_type, (int32_t)(duration_sec * 1000), &disc, nimble_gap_event, NULL);
    if (rc != 0) {
        if (!quiet) {
            notify_state(BLE_HID_STATE_IDLE, NULL, NULL);
        }
        return false;
    }

    xSemaphoreTake(s_scan_done_sem, pdMS_TO_TICKS((duration_sec + 1) * 1000));
    ble_gap_disc_cancel();

    if (s_abort_watch) {
        return false;
    }

    if (s_best_candidate.found) {
        if (connect_and_subscribe(&s_best_candidate)) {
            return true;
        }
        notify_state(BLE_HID_STATE_DISCONNECTED, NULL, NULL);
        return false;
    }

    if (!quiet) {
        notify_state(BLE_HID_STATE_IDLE, NULL, NULL);
    }
    return false;
}

static void ble_worker_task(void *arg)
{
    for (int i = 0; i < 30 && !ble_hs_synced(); i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    /* Check on boot whether bonded keyboards are present and start watching */
    s_num_bonded = 0;
    ble_store_util_bonded_peers(s_bonded_peers, &s_num_bonded, MAX_BONDS_CHECK);
    if (s_num_bonded > 0) {
        ble_cmd_t auto_cmd = {.type = CMD_AUTO_RECONNECT, .param = 10};
        xQueueSend(s_cmd_queue, &auto_cmd, 0);
    }

    ble_cmd_t cmd;
    while (true) {
        if (xQueueReceive(s_cmd_queue, &cmd, portMAX_DELAY) == pdTRUE) {
            if (cmd.type == CMD_SCAN_CONNECT) {
                scan_once(cmd.param > 0 ? cmd.param : 5, false, false);
            } else if (cmd.type == CMD_AUTO_RECONNECT) {
                /* Quietly watch for bonded keyboard wake-up until connected or interrupted */
                while (s_auto_reconnect &&
                       s_conn_handle == BLE_HS_CONN_HANDLE_NONE &&
                       uxQueueMessagesWaiting(s_cmd_queue) == 0) {
                    if (scan_once(cmd.param > 0 ? cmd.param : 10, true, true)) {
                        break;
                    }
                    if (uxQueueMessagesWaiting(s_cmd_queue) > 0) {
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(250));
                }
            } else if (cmd.type == CMD_FORGET_BONDS) {
                s_auto_reconnect = false;
                memset(&s_cached_map, 0, sizeof(s_cached_map));
                if (s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
                    ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
                    vTaskDelay(pdMS_TO_TICKS(150));
                }
                ble_store_clear();
                notify_state(BLE_HID_STATE_IDLE, NULL, NULL);
            }
        }
    }
}

static void nimble_host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_hid_init(ble_hid_key_cb_t key_cb, ble_hid_state_cb_t state_cb, void *cb_ctx)
{
    s_key_cb = key_cb;
    s_state_cb = state_cb;
    s_cb_ctx = cb_ctx;

    s_state_mux = xSemaphoreCreateMutex();
    s_scan_done_sem = xSemaphoreCreateBinary();
    s_op_sem = xSemaphoreCreateBinary();
    s_enc_sem = xSemaphoreCreateBinary();
    s_cmd_queue = xQueueCreate(8, sizeof(ble_cmd_t));
    if (!s_state_mux || !s_scan_done_sem || !s_op_sem || !s_enc_sem || !s_cmd_queue) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "mem_release returned %s", esp_err_to_name(ret));
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_bt_controller_enable failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = esp_nimble_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_nimble_init failed: %s", esp_err_to_name(ret));
        return ret;
    }

    ble_store_config_init();
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;

    ret = esp_nimble_enable(nimble_host_task);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "esp_nimble_enable failed: %s", esp_err_to_name(ret));
        return ret;
    }

    xTaskCreate(ble_worker_task, "ble_hid_worker", 6144, NULL, 5, NULL);
    ESP_LOGI(TAG, "NimBLE HOGP keyboard host initialized");
    return ESP_OK;
}

esp_err_t ble_hid_start_scan(uint32_t duration_sec)
{
    if (s_cmd_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_auto_reconnect = true;
    s_abort_watch = true;
    xSemaphoreGive(s_scan_done_sem);
    ble_cmd_t cmd = {.type = CMD_SCAN_CONNECT, .param = duration_sec};
    return (xQueueSend(s_cmd_queue, &cmd, 0) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t ble_hid_forget_bonds(void)
{
    if (s_cmd_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    s_auto_reconnect = false;
    s_abort_watch = true;
    xSemaphoreGive(s_scan_done_sem);
    ble_cmd_t cmd = {.type = CMD_FORGET_BONDS, .param = 0};
    return (xQueueSend(s_cmd_queue, &cmd, 0) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

void ble_hid_get_status(ble_hid_status_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_state_mux == NULL) {
        memset(out, 0, sizeof(*out));
        return;
    }
    xSemaphoreTake(s_state_mux, portMAX_DELAY);
    *out = s_status;
    xSemaphoreGive(s_state_mux);
}
