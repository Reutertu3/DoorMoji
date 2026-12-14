// DoorMoji firmware: shows text, pixel art, emotes, images and GIFs that DoorMoji Studio sends over Bluetooth.
// The last content and the settings stay after a power cycle. A long press on the screen opens the touch menu.
#include <stdlib.h>
#include <string.h>

#include "ble.h"
#include "board.h"
#include "content.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"
#include "esp_partition.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "menu.h"
#include "net.h"
#include "miniz.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "demo.h"
#include "player.h"
#include "preset.h"
#include "proto.h"
#include "seq.h"

static const char *TAG = "doormoji";

typedef struct {
    uint8_t type;
    uint8_t *payload;
    uint32_t len;
    bool reply;           // true: answer on Bluetooth
    TaskHandle_t waiter;  // the web server task: gets a notification with the status
} message;

static int web_result;  // for waiter; only the web server task waits

static QueueHandle_t queue;

long dm_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    // The inflater in ROM. Its state (11 KB) is on the heap: the LVGL task also decodes (player.c).
    tinfl_decompressor *d = malloc(sizeof *d);
    if (!d) return -1;
    tinfl_init(d);
    size_t in = n, out = cap;
    tinfl_status s = tinfl_decompress(d, src, &in, dst, dst, &out,
                                      TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(d);
    return s == TINFL_STATUS_DONE ? (long)out : -1;
}

// The sequence (seq.c) in the "sequence" partition. Writes go in 4 KB pieces: each write stops the flash cache
// for a short time only, and the panel DMA continues from PSRAM (CONFIG_SPIRAM_XIP_FROM_PSRAM).
static const esp_partition_t *seq_part;

static bool seq_read(uint32_t off, void *buf, uint32_t n) { return !esp_partition_read(seq_part, off, buf, n); }

static bool seq_write(uint32_t off, const void *buf, uint32_t n) {
    for (uint32_t at = 0; at < n; at += 4096)
        if (esp_partition_write(seq_part, off + at, (const uint8_t *)buf + at, n - at < 4096 ? n - at : 4096))
            return false;
    return true;
}

static bool seq_erase(uint32_t off, uint32_t n) { return !esp_partition_erase_range(seq_part, off, n); }

// The last text or image, in the "content" partition: header in the first sector, payload after it.
#define STORE_MAGIC 0x31534D44  // "DMS1"
#define STORE_DATA 4096
typedef struct {
    uint32_t magic, len, crc;
    uint8_t type;
    uint8_t tap;  // 1: a quick status from the menu (menu_allow_tap)
} store_header;

static const esp_partition_t *store_part(void) {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "content");
}

static void store_save(uint8_t type, const uint8_t *p, uint32_t len, bool tap) {
    const esp_partition_t *part = store_part();
    if (!part || STORE_DATA + len > part->size) return;
    // The header goes last: a power loss during the write leaves no header, not a broken image.
    size_t erase = (STORE_DATA + len + 4095) & ~4095u;
    store_header h;
    memset(&h, 0, sizeof h);
    h.magic = STORE_MAGIC, h.len = len, h.crc = dm_crc32(0, p, len), h.type = type, h.tap = tap;
    if (esp_partition_erase_range(part, 0, erase) || esp_partition_write(part, STORE_DATA, p, len) ||
        esp_partition_write(part, 0, &h, sizeof h))
        ESP_LOGE(TAG, "store: write failed");
}

static bool store_load(void) {
    const esp_partition_t *part = store_part();
    store_header h;
    int r = DM_ERR_FORMAT;
    if (!part || esp_partition_read(part, 0, &h, sizeof h) || h.magic != STORE_MAGIC || h.len > DM_MAX_PAYLOAD)
        return false;
    uint8_t *p = malloc(h.len ? h.len : 1);
    if (p && !esp_partition_read(part, STORE_DATA, p, h.len) && dm_crc32(0, p, h.len) == h.crc) {
        lvgl_port_lock(0);
        r = content_apply(h.type, p, h.len);
        menu_allow_tap(r == DM_OK && h.tap == 1);
        lvgl_port_unlock();
        ESP_LOGI(TAG, "stored content 0x%02x, %lu bytes: status %d", h.type, (unsigned long)h.len, r);
    }
    free(p);
    return r == DM_OK;
}

// The name of the display (RENAME): Bluetooth and mDNS.
static char dev_name[DM_NAME_MAX + 1] = DM_NAME;

static void name_load(void) {
    nvs_handle_t n;
    char buf[DM_NAME_MAX + 1];
    size_t len = sizeof buf;
    if (nvs_open("doormoji", NVS_READONLY, &n) != ESP_OK) return;
    if (nvs_get_str(n, "name", buf, &len) == ESP_OK && dm_name_check((const uint8_t *)buf, (uint32_t)strlen(buf)) == DM_OK)
        memcpy(dev_name, buf, sizeof buf);
    nvs_close(n);
}

static void name_save(void) {
    nvs_handle_t n;
    if (nvs_open("doormoji", NVS_READWRITE, &n) != ESP_OK) return;
    nvs_set_str(n, "name", dev_name);
    nvs_commit(n);
    nvs_close(n);
}

static menu_settings settings_load(void) {
    nvs_handle_t n;
    menu_settings s = {.brightness = DM_DEFAULT_BRIGHTNESS, .sleep = DM_DEFAULT_SLEEP, .pin = DM_DEFAULT_PIN,
                       .grace = DM_DEFAULT_PIN_GRACE, .tap = DM_TAP_NEXT_STATUS, .menu_close = DM_DEFAULT_MENU_CLOSE,
                       .calib = DM_CALIB_NEUTRAL};
    if (nvs_open("doormoji", NVS_READONLY, &n) == ESP_OK) {
        size_t len = sizeof s.pin;
        nvs_get_u8(n, "bright", &s.brightness);
        nvs_get_u8(n, "sleep", &s.sleep);
        nvs_get_u8(n, "grace", &s.grace);
        nvs_get_u8(n, "tap", &s.tap);
        nvs_get_u8(n, "menuclose", &s.menu_close);
        if (nvs_get_str(n, "pin", s.pin, &len) != ESP_OK) memcpy(s.pin, DM_DEFAULT_PIN, sizeof DM_DEFAULT_PIN);
        len = sizeof s.calib;
        if (nvs_get_blob(n, "calib", &s.calib, &len) != ESP_OK || len != sizeof s.calib) s.calib = (dm_calib)DM_CALIB_NEUTRAL;
        nvs_close(n);
    }
    return s;  // menu_init checks the values
}

static void settings_save(const menu_settings *s) {
    nvs_handle_t n;
    if (nvs_open("doormoji", NVS_READWRITE, &n) == ESP_OK) {
        nvs_set_u8(n, "bright", s->brightness);
        nvs_set_u8(n, "sleep", s->sleep);
        nvs_set_u8(n, "grace", s->grace);
        nvs_set_u8(n, "tap", s->tap);
        nvs_set_u8(n, "menuclose", s->menu_close);
        nvs_set_str(n, "pin", s->pin);
        nvs_set_blob(n, "calib", &s->calib, sizeof s->calib);
        nvs_commit(n);
        nvs_close(n);
    }
}

// From the menu (LVGL task): app_task shows and stores it, as a message from the phone.
static void menu_show(uint8_t type, const uint8_t *p, uint32_t len) {
    message m = {type, malloc(len ? len : 1), len, false, NULL};
    if (!m.payload) return;
    memcpy(m.payload, p, len);
    if (xQueueSend(queue, &m, 0) != pdTRUE) free(m.payload);
}

// From the web server task: the message goes through app_task as a message from the phone does.
static int web_apply(uint8_t type, const uint8_t *p, uint32_t len) {
    message m = {type, malloc(len ? len : 1), len, false, xTaskGetCurrentTaskHandle()};
    if (!m.payload) return DM_ERR_MEMORY;
    memcpy(m.payload, p, len);
    ulTaskNotifyTake(pdTRUE, 0);
    if (xQueueSend(queue, &m, pdMS_TO_TICKS(2000)) != pdTRUE) {
        free(m.payload);
        return DM_ERR_BUSY;
    }
    return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(15000)) ? web_result : DM_ERR_BUSY;
}

static void web_random(uint8_t *buf, size_t n) { esp_fill_random(buf, n); }

static int web_pin_check(const char *pin, uint32_t *wait_ms) {
    lvgl_port_lock(0);
    int r = menu_pin_check(pin, wait_ms);
    lvgl_port_unlock();
    return r;
}

static void web_settings(menu_settings *s) {
    lvgl_port_lock(0);
    menu_get_settings(s);
    lvgl_port_unlock();
}

static void web_sleep(uint8_t index) {
    lvgl_port_lock(0);
    menu_set_sleep(index);
    lvgl_port_unlock();
}

static void menu_status(char *buf, size_t cap) {
    int left = ble_pairing_left_s(), up = (int)(esp_timer_get_time() / 60000000);
    char pairing[40], address[32], sequence[100] = "";
    lvgl_port_lock(0);  // the web server task also calls this; the lock is recursive
    if (player_status(sequence, sizeof sequence - 1)) strcat(sequence, "\n");
    lvgl_port_unlock();
    if (left < 0) snprintf(pairing, sizeof pairing, "open (no phone paired)");
    else if (left > 0) snprintf(pairing, sizeof pairing, "open for %d s", left);
    else snprintf(pairing, sizeof pairing, "closed");
    snprintf(buf, cap,
             "%sName: %s\nPhone: %s\nPaired phones: %d\nNew pairing: %s\nWi-Fi: %s\nFree memory: %u KB + %u KB\n"
             "On for %d h %02d min\nFirmware %s",
             sequence, dev_name, ble_connected() ? "connected" : "not connected", ble_bonds(), pairing,
             net_address(address, sizeof address) ? address : "not connected",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), up / 60, up % 60,
             esp_app_get_description()->version);
}

// From the Bluetooth task: a message goes to app_task, which has the stack for the inflater and may block.
static void on_message(void *ctx, int status, uint8_t type, uint8_t *payload, uint32_t len) {
    message m = {type, payload, len, true, NULL};
    if (status != DM_OK) {
        ble_send_result((uint8_t)status);
    } else if (xQueueSend(queue, &m, 0) != pdTRUE) {
        free(payload);
        ble_send_result(DM_ERR_BUSY);
    }
}

static void app_task(void *arg) {
    message m;
    for (;;) {
        xQueueReceive(queue, &m, portMAX_DELAY);
        int r = DM_ERR_FORMAT;
        if (m.type == DM_BRIGHTNESS && m.len == 1) {
            lvgl_port_lock(0);
            menu_brightness(m.payload[0]);
            lvgl_port_unlock();
            r = DM_OK;
        } else if (m.type == DM_PIN) {
            lvgl_port_lock(0);
            r = menu_set_pin(m.payload, m.len);
            lvgl_port_unlock();
        } else if (m.type == DM_TEXT || m.type == DM_IMAGE || m.type == DM_EFFECT) {
            lvgl_port_lock(0);
            player_stop();
            r = content_apply(m.type, m.payload, m.len);
            lvgl_port_unlock();
            if (r == DM_OK) dm_seq_deactivate();
        } else if (m.type == DM_RENAME) {
            r = dm_name_check(m.payload, m.len);
            if (r == DM_OK) {
                memcpy(dev_name, m.payload, m.len), dev_name[m.len] = 0;
                name_save();
                ble_set_name(dev_name);
                net_set_name(dev_name);
            }
        } else if (m.type == DM_CALIB) {
            dm_calib c;
            if (dm_calib_parse(m.payload, m.len, &c)) {
                lvgl_port_lock(0);
                menu_calibrate(&c);
                lvgl_port_unlock();
                r = DM_OK;
            }
        } else if (m.type == DM_PRESET) {
            r = dm_preset_set(m.payload, m.len);
            if (r == DM_OK) {
                lvgl_port_lock(0);
                menu_presets_changed();
                lvgl_port_unlock();
            }
        } else if (m.type == DM_SEQ_BEGIN) {
            lvgl_port_lock(0);
            player_stop();
            lvgl_port_unlock();
            r = dm_seq_begin(m.payload, m.len);
        } else if (m.type == DM_SEQ_STEP) {
            r = dm_seq_add(m.payload, m.len);
        } else if (m.type == DM_SEQ_END) {
            r = dm_seq_end(m.payload, m.len);
            if (r == DM_OK) {
                lvgl_port_lock(0);
                r = player_start(esp_random());
                lvgl_port_unlock();
            }
        }
        ESP_LOGI(TAG, "message 0x%02x, %lu bytes: status %d", m.type, (unsigned long)m.len, r);
        if (m.reply) ble_send_result((uint8_t)r);
        if (m.waiter) web_result = r, xTaskNotifyGive(m.waiter);
        bool from_menu = !m.reply && !m.waiter;
        bool content = m.type == DM_TEXT || m.type == DM_IMAGE || m.type == DM_EFFECT;
        if (r == DM_OK && (content || m.type == DM_SEQ_END)) {
            lvgl_port_lock(0);
            menu_allow_tap(from_menu);
            lvgl_port_unlock();
        }
        if (r == DM_OK && content) store_save(m.type, m.payload, m.len, from_menu);
        free(m.payload);
    }
}

void app_main(void) {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);

    menu_settings s = settings_load();
    name_load();
    ble_set_name(dev_name);
    net_set_name(dev_name);
    board_init(s.brightness);
    queue = xQueueCreate(1, sizeof(message));
    static const menu_platform plat = {board_backlight, settings_save,  menu_show,    menu_status,
                                       ble_forget_all,  ble_allow_pairing, net_scan, net_networks,
                                       net_saved,       net_connect,     net_forget,     net_status,
                                       board_calibrate};
    // The quick statuses use the last DM_PRESET_AREA bytes of the partition "sequence"; the sequence the rest.
    seq_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "sequence");
    if (seq_part && seq_part->size < 2 * DM_PRESET_AREA) seq_part = NULL;
    static dm_seq_store seq_store = {seq_read, seq_write, seq_erase, 0};
    if (seq_part) seq_store.size = seq_part->size - DM_PRESET_AREA, dm_preset_init(&seq_store, seq_store.size);
    lvgl_port_lock(0);
    content_init();
    menu_init(&plat, s);
    if (seq_part) dm_seq_init(&seq_store);
    int r = player_start(esp_random());
    lvgl_port_unlock();
    // No content from the app yet (first start): the built-in sequence plays until the app sends something.
    if ((DM_BENCH || (r != DM_OK && !store_load())) && seq_part) {
        r = dm_demo_install();
        lvgl_port_lock(0);
        if (r == DM_OK) r = player_start(esp_random());
        menu_allow_tap(r == DM_OK);
        lvgl_port_unlock();
        ESP_LOGI(TAG, "built-in sequence: status %d", r);
    }

    // The inflater state is on the heap (dm_inflate): the stack needs no room for it.
    xTaskCreatePinnedToCore(app_task, "app", 12 * 1024, NULL, 5, NULL, 1);
    ble_start(on_message);
    static const web_platform web = {web_apply,      web_pin_check,  menu_status,       web_settings,
                                     web_sleep,      ble_forget_all, ble_allow_pairing, web_random};
    net_start(&web);
}
