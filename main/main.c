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
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "menu.h"
#include "miniz.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "proto.h"

static const char *TAG = "doormoji";

typedef struct {
    uint8_t type;
    uint8_t *payload;
    uint32_t len;
    bool reply;  // false: from the touch menu
} message;

static QueueHandle_t queue;

long dm_inflate(const uint8_t *src, size_t n, uint8_t *dst, size_t cap) {
    // The inflater in ROM. It keeps its state (11 KB) on the stack: see the stack of app_task.
    size_t r = tinfl_decompress_mem_to_mem(dst, cap, src, n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    return r == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED ? -1 : (long)r;
}

// The last text or image, in the "content" partition: header in the first sector, payload after it.
#define STORE_MAGIC 0x31534D44  // "DMS1"
#define STORE_DATA 4096
typedef struct {
    uint32_t magic, len, crc;
    uint8_t type;
} store_header;

static const esp_partition_t *store_part(void) {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "content");
}

static void store_save(uint8_t type, const uint8_t *p, uint32_t len) {
    const esp_partition_t *part = store_part();
    if (!part || STORE_DATA + len > part->size) return;
    // The header goes last: a power loss during the write leaves no header, not a broken image.
    size_t erase = (STORE_DATA + len + 4095) & ~4095u;
    store_header h = {STORE_MAGIC, len, dm_crc32(0, p, len), type};
    if (esp_partition_erase_range(part, 0, erase) || esp_partition_write(part, STORE_DATA, p, len) ||
        esp_partition_write(part, 0, &h, sizeof h))
        ESP_LOGE(TAG, "store: write failed");
}

static void store_load(void) {
    const esp_partition_t *part = store_part();
    store_header h;
    if (!part || esp_partition_read(part, 0, &h, sizeof h) || h.magic != STORE_MAGIC || h.len > DM_MAX_PAYLOAD) return;
    uint8_t *p = malloc(h.len ? h.len : 1);
    if (p && !esp_partition_read(part, STORE_DATA, p, h.len) && dm_crc32(0, p, h.len) == h.crc) {
        lvgl_port_lock(0);
        int r = content_apply(h.type, p, h.len);
        lvgl_port_unlock();
        ESP_LOGI(TAG, "stored content 0x%02x, %lu bytes: status %d", h.type, (unsigned long)h.len, r);
    }
    free(p);
}

static menu_settings settings_load(void) {
    nvs_handle_t n;
    menu_settings s = {.brightness = 200};
    if (nvs_open("doormoji", NVS_READONLY, &n) == ESP_OK) {
        nvs_get_u8(n, "bright", &s.brightness);
        nvs_get_u8(n, "sleep", &s.sleep);
        nvs_close(n);
    }
    return s;
}

static void settings_save(const menu_settings *s) {
    nvs_handle_t n;
    if (nvs_open("doormoji", NVS_READWRITE, &n) == ESP_OK) {
        nvs_set_u8(n, "bright", s->brightness);
        nvs_set_u8(n, "sleep", s->sleep);
        nvs_commit(n);
        nvs_close(n);
    }
}

// From the menu (LVGL task): app_task shows and stores it, as a message from the phone.
static void menu_show(const uint8_t *p, uint32_t len) {
    message m = {DM_TEXT, malloc(len), len, false};
    if (!m.payload) return;
    memcpy(m.payload, p, len);
    if (xQueueSend(queue, &m, 0) != pdTRUE) free(m.payload);
}

static void menu_status(char *buf, size_t cap) {
    int left = ble_pairing_left_s(), up = (int)(esp_timer_get_time() / 60000000);
    char pairing[40];
    if (left < 0) snprintf(pairing, sizeof pairing, "open (no phone paired)");
    else if (left > 0) snprintf(pairing, sizeof pairing, "open for %d s", left);
    else snprintf(pairing, sizeof pairing, "closed");
    snprintf(buf, cap,
             "Phone: %s\nPaired phones: %d\nNew pairing: %s\nFree memory: %u KB + %u KB\nOn for %d h %02d min\n"
             "Firmware %s",
             ble_connected() ? "connected" : "not connected", ble_bonds(), pairing,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), up / 60, up % 60,
             esp_app_get_description()->version);
}

// From the Bluetooth task: a message goes to app_task, which has the stack for the inflater and may block.
static void on_message(void *ctx, int status, uint8_t type, uint8_t *payload, uint32_t len) {
    message m = {type, payload, len, true};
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
        } else if (m.type == DM_TEXT || m.type == DM_IMAGE) {
            lvgl_port_lock(0);
            r = content_apply(m.type, m.payload, m.len);
            lvgl_port_unlock();
        }
        ESP_LOGI(TAG, "message 0x%02x, %lu bytes: status %d", m.type, (unsigned long)m.len, r);
        if (m.reply) ble_send_result((uint8_t)r);
        if (r == DM_OK && m.type != DM_BRIGHTNESS) store_save(m.type, m.payload, m.len);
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
    board_init(s.brightness);
    queue = xQueueCreate(1, sizeof(message));
    static const menu_platform plat = {board_backlight, settings_save, menu_show, menu_status};
    lvgl_port_lock(0);
    content_init();
    menu_init(&plat, s);
    lvgl_port_unlock();
    store_load();

    xTaskCreatePinnedToCore(app_task, "app", 20 * 1024, NULL, 5, NULL, 1);
    ble_start(on_message);
}
