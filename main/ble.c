// GATT server: one service, RX (the phone writes frames) and TX (results as notifications).
//
// Security: RX needs an encrypted, authenticated (MITM) link. The device shows a random 6-digit code on its screen;
// the phone asks for it. New phones can pair only while no phone is bonded, or for DM_PAIRING_WINDOW_S seconds
// after power-on or after "Allow a new phone" on the PIN page of the menu: a person at the door cannot take over
// the sign.
#include "ble.h"

#include <stdio.h>
#include <string.h>

#include "config.h"
#include "content.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

// Power: an idle link moves to a slow connection interval; the next write asks for the fast one again.
#define IDLE_US (DM_BLE_IDLE_S * 1000000LL)
#define WINDOW_US (DM_PAIRING_WINDOW_S * 1000000LL)

static const char *TAG = "ble";
static dm_parser parser;
static uint16_t conn = BLE_HS_CONN_HANDLE_NONE, tx_handle;
static uint8_t own_addr_type;
static esp_timer_handle_t idle_timer, window_timer;
static bool slow;
static int64_t window_end = WINDOW_US;  // esp_timer time

void ble_store_config_init(void);

// d00e0001-5a1e-4b1d-9d3c-1d0bd7a1a001 (service), ...0002 (RX), ...0003 (TX). Byte order: little endian.
#define DM_UUID(n) BLE_UUID128_INIT(0x01, 0xa0, 0xa1, 0xd7, 0x0b, 0x1d, 0x3c, 0x9d, 0x1d, 0x4b, 0x1e, 0x5a, n, 0, 0x0e, 0xd0)
static const ble_uuid128_t svc_uuid = DM_UUID(1), rx_uuid = DM_UUID(2), tx_uuid = DM_UUID(3);

static void notice(const char *text) {
    if (lvgl_port_lock(1000)) {
        content_notice(text);
        lvgl_port_unlock();
    }
}

// Units of 1.25 ms and 10 ms. Slow: 50..100 ms with latency 4, the radio of the display wakes about each 0.5 s.
static void conn_speed(bool fast) {
    if (conn == BLE_HS_CONN_HANDLE_NONE || slow != fast) return;
    struct ble_gap_upd_params p = fast ? (struct ble_gap_upd_params){.itvl_min = 6, .itvl_max = 12, .supervision_timeout = 400}
                                       : (struct ble_gap_upd_params){.itvl_min = 40, .itvl_max = 80, .latency = 4,
                                                                     .supervision_timeout = 600};
    if (ble_gap_update_params(conn, &p) == 0) slow = !fast;
}

static void on_idle(void *arg) { conn_speed(false); }

static void idle_restart(void) {
    esp_timer_stop(idle_timer);
    esp_timer_start_once(idle_timer, IDLE_US);
}

static int rx_access(uint16_t c, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return 0;
    conn_speed(true);
    idle_restart();
    for (struct os_mbuf *om = ctxt->om; om; om = SLIST_NEXT(om, om_next))
            dm_parser_feed(&parser, om->om_data, om->om_len);
    return 0;
}

static int tx_access(uint16_t c, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg) {
    return BLE_ATT_ERR_READ_NOT_PERMITTED;
}

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &svc_uuid.u,
     .characteristics = (struct ble_gatt_chr_def[]){
         {.uuid = &rx_uuid.u, .access_cb = rx_access,
          .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC |
                   BLE_GATT_CHR_F_WRITE_AUTHEN},
         {.uuid = &tx_uuid.u, .access_cb = tx_access, .val_handle = &tx_handle, .flags = BLE_GATT_CHR_F_NOTIFY},
         {0}}},
    {0}};

static bool pairing_allowed(void) {
    int bonds = 0;
    ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &bonds);
    return bonds == 0 || esp_timer_get_time() < window_end;
}

static void advertise(void);

static int gap_event(struct ble_gap_event *e, void *arg) {
    switch (e->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (e->connect.status) {
            advertise();
            return 0;
        }
        conn = e->connect.conn_handle;
        slow = false;
        idle_restart();
        dm_parser_reset(&parser);
        ESP_LOGI(TAG, "connected");
        return 0;
    case BLE_GAP_EVENT_DISCONNECT:
        ESP_LOGI(TAG, "disconnected, reason 0x%x", e->disconnect.reason);
        conn = BLE_HS_CONN_HANDLE_NONE;
        esp_timer_stop(idle_timer);
        dm_parser_reset(&parser);
        notice(NULL);
        advertise();
        return 0;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        advertise();
        return 0;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        if (e->passkey.params.action != BLE_SM_IOACT_DISP || !pairing_allowed()) {
            ESP_LOGW(TAG, "pairing refused: window closed");
            ble_gap_terminate(e->passkey.conn_handle, BLE_ERR_AUTH_FAIL);
            return 0;
        }
        struct ble_sm_io io = {.action = BLE_SM_IOACT_DISP, .passkey = esp_random() % 1000000};
        char text[48];
        snprintf(text, sizeof text, "Pairing code\n%06lu", (unsigned long)io.passkey);
        notice(text);
        ble_sm_inject_io(e->passkey.conn_handle, &io);
        return 0;
    }
    case BLE_GAP_EVENT_ENC_CHANGE:
        ESP_LOGI(TAG, "encryption: status %d", e->enc_change.status);
        notice(NULL);
        return 0;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        // The phone lost its bond. It may pair again only as a new phone may.
        if (!pairing_allowed()) return BLE_GAP_REPEAT_PAIRING_IGNORE;
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(e->repeat_pairing.conn_handle, &d) == 0) ble_store_util_delete_peer(&d.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "MTU %d", e->mtu.value);
        return 0;
    }
    return 0;
}

static char name[DM_NAME_MAX + 1] = DM_NAME;
static bool started;

static void advertise(void) {
    struct ble_hs_adv_fields f = {0};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.uuids128 = (ble_uuid128_t *)&svc_uuid;
    f.num_uuids128 = 1;
    f.uuids128_is_complete = 1;
    ble_gap_adv_set_fields(&f);
    struct ble_hs_adv_fields rsp = {0};
    rsp.name = (const uint8_t *)name;
    rsp.name_len = (uint8_t)strlen(name);
    rsp.name_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&rsp);
    // Fast while a new phone can pair, then slow: a paired phone finds the display in a few seconds.
    bool fast = pairing_allowed();
    struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN,
                                   .itvl_min = BLE_GAP_ADV_ITVL_MS(fast ? DM_ADV_FAST_MS : DM_ADV_SLOW_MS),
                                   .itvl_max = BLE_GAP_ADV_ITVL_MS((fast ? DM_ADV_FAST_MS : DM_ADV_SLOW_MS) * 3 / 2)};
    int rc = ble_gap_adv_start(own_addr_type, NULL, BLE_HS_FOREVER, &p, gap_event, NULL);
    if (rc && rc != BLE_HS_EALREADY) ESP_LOGE(TAG, "advertising: %d", rc);
}

static void restart_advertising(void);
static void on_window_end(void *arg) { restart_advertising(); }

static void on_sync(void) {
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &own_addr_type);
    advertise();
}

static void host_task(void *arg) {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_send_result(uint8_t code) {
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    uint8_t f[12];
    struct os_mbuf *om = ble_hs_mbuf_from_flat(f, dm_result_frame(f, code));
    if (om) ble_gatts_notify_custom(conn, tx_handle, om);
}

bool ble_connected(void) { return conn != BLE_HS_CONN_HANDLE_NONE; }

int ble_bonds(void) {
    int n = 0;
    ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &n);
    return n;
}

int ble_pairing_left_s(void) {
    if (ble_bonds() == 0) return -1;
    int64_t left = (window_end - esp_timer_get_time()) / 1000000;
    return left > 0 ? (int)left : 0;
}

void ble_set_name(const char *n) {
    snprintf(name, sizeof name, "%s", n);
    if (!started) return;
    ble_svc_gap_device_name_set(name);
    restart_advertising();  // while a phone is connected, the next advertising has the new name
}

static void restart_advertising(void) {
    if (ble_gap_adv_active() && ble_gap_adv_stop() == 0) advertise();
}

void ble_allow_pairing(void) {
    window_end = esp_timer_get_time() + WINDOW_US;
    esp_timer_stop(window_timer);
    esp_timer_start_once(window_timer, WINDOW_US);
    restart_advertising();
}

void ble_forget_all(void) {
    if (conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    ble_store_clear();
    restart_advertising();
}

void ble_start(dm_on_message cb) {
    dm_parser_init(&parser, cb, NULL);
    const esp_timer_create_args_t idle = {.callback = on_idle, .name = "ble_idle"};
    const esp_timer_create_args_t window = {.callback = on_window_end, .name = "ble_window"};
    ESP_ERROR_CHECK(esp_timer_create(&idle, &idle_timer));
    ESP_ERROR_CHECK(esp_timer_create(&window, &window_timer));
    ESP_ERROR_CHECK(esp_timer_start_once(window_timer, WINDOW_US));
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;  // bond list full: the oldest goes
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_DISP_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(services));
    ESP_ERROR_CHECK(ble_gatts_add_svcs(services));
    ble_svc_gap_device_name_set(name);
    ble_store_config_init();
    started = true;
    nimble_port_freertos_init(host_task);
}
