#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "menu.h"
#include "proto.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mdns.h"
#include "nvs.h"

#define MAX_NETWORKS 10
#define SAVED 5        // networks with a connection: the display keeps their passwords
#define NEW_TRIES 3    // tries of a new network before the saved networks again

static char instance[DM_NAME_MAX + 1] = DM_NAME;  // the mDNS instance name: the name of the display

void net_set_name(const char *name) {
    snprintf(instance, sizeof instance, "%s", name);
    mdns_instance_name_set(instance);  // before net_start: no mDNS yet, and net_start uses the new name
}

static const char *TAG = "net";
static SemaphoreHandle_t lock;  // the strings below: the event task writes, the menu reads
static enum { OFF, CONNECTING, RETRY, UP } state;
static bool started, auth_failed, joined, scan_done = true;
static int reason;                    // of the last disconnection
static int64_t tried_at, retry_at;   // ms: the start of the try, the next try
static char ssid[33], ip[16], networks[MAX_NETWORKS * 34];
static esp_timer_handle_t retry;
static httpd_handle_t server;

// The saved networks, the newest connection first (NVS "wifi"/"saved"). The driver keeps no network in flash: at
// each start the display tries the saved networks in this order.
typedef struct {
    char ssid[33], pass[65];
} saved_net;
static saved_net saved[SAVED];
static int attempt;    // the index in saved of the network that the driver tries; -1: a new network
static int new_fails;  // failed tries of the new network
static char pass[65];  // the password that the driver tries

// --- Web server ------------------------------------------------------------------------------------------------

static esp_err_t handle(httpd_req_t *req) {
    size_t len = req->content_len;
    if (len > WEB_MAX_BODY) {
        httpd_resp_send_err(req, HTTPD_413_CONTENT_TOO_LARGE, "Too large");
        return ESP_FAIL;
    }
    uint8_t *body = malloc(len ? len : 1);
    web_response *r = malloc(sizeof *r);
    if (!body || !r) {
        free(body), free(r);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No memory");
        return ESP_FAIL;
    }
    for (size_t at = 0; at < len;) {
        int n = httpd_req_recv(req, (char *)body + at, len - at);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) {
            free(body), free(r);
            return ESP_FAIL;
        }
        at += (size_t)n;
    }
    char cookie[256] = "", csrf[4] = "";
    if (httpd_req_get_hdr_value_str(req, "Cookie", cookie, sizeof cookie) != ESP_OK) cookie[0] = 0;
    if (httpd_req_get_hdr_value_str(req, "X-DoorMoji", csrf, sizeof csrf) != ESP_OK) csrf[0] = 0;
    web_handle(req->method == HTTP_POST ? "POST" : "GET", req->uri, cookie, !strcmp(csrf, "1"), body, len,
               (uint32_t)(esp_timer_get_time() / 1000), r);
    free(body);
    char status[32];
    snprintf(status, sizeof status, "%d %s", r->code, r->code == 200 ? "OK" : "Error");
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, r->type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (r->cookie[0]) httpd_resp_set_hdr(req, "Set-Cookie", r->cookie);
    esp_err_t e = httpd_resp_send(req, r->body, (ssize_t)r->len);
    free(r);
    return e;
}

// DoorMoji Studio (web) from the partition "studio": public files, gzip. The API behind it needs the login.
static esp_err_t handle_studio(httpd_req_t *req) {
    if (req->uri[7] != '/') {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/studio/");
        return httpd_resp_send(req, NULL, 0);
    }
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x42, "studio");
    uint8_t *buf = heap_caps_malloc(4096 > WEB_ASSET_HEAD ? 4096 : WEB_ASSET_HEAD, MALLOC_CAP_SPIRAM);
    web_asset a;
    if (!buf || !part || esp_partition_read(part, 0, buf, WEB_ASSET_HEAD) ||
        !web_asset_find(buf, WEB_ASSET_HEAD, part->size, req->uri + 8, &a)) {
        free(buf);
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found. Flash DoorMoji Studio (README).");
    }
    char etag[12], have[16];
    snprintf(etag, sizeof etag, "\"%08lx\"", (unsigned long)a.etag);
    httpd_resp_set_hdr(req, "ETag", etag);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    if (httpd_req_get_hdr_value_str(req, "If-None-Match", have, sizeof have) == ESP_OK && !strcmp(have, etag)) {
        free(buf);
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }
    httpd_resp_set_type(req, a.type);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    esp_err_t e = ESP_OK;
    for (uint32_t at = 0; at < a.len && e == ESP_OK; at += 4096) {
        uint32_t n = a.len - at < 4096 ? a.len - at : 4096;
        e = esp_partition_read(part, a.off + at, buf, n);
        if (e == ESP_OK) e = httpd_resp_send_chunk(req, (const char *)buf, (ssize_t)n);
    }
    free(buf);
    return e == ESP_OK ? httpd_resp_send_chunk(req, NULL, 0) : e;
}

static void start_server(void) {
    if (server) return;
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.uri_match_fn = httpd_uri_match_wildcard;
    c.stack_size = 8192;
    c.max_open_sockets = 4;
    c.lru_purge_enable = true;
    if (httpd_start(&server, &c) != ESP_OK) {
        ESP_LOGE(TAG, "web server did not start");
        return;
    }
    httpd_uri_t studio = {.uri = "/studio*", .method = HTTP_GET, .handler = handle_studio};
    httpd_register_uri_handler(server, &studio);
    httpd_uri_t get = {.uri = "/*", .method = HTTP_GET, .handler = handle};
    httpd_uri_t post = {.uri = "/*", .method = HTTP_POST, .handler = handle};
    httpd_register_uri_handler(server, &get);
    httpd_register_uri_handler(server, &post);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(DM_HOSTNAME);
        mdns_instance_name_set(instance);
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
}

// --- Wi-Fi -----------------------------------------------------------------------------------------------------

static int saved_count(void) {
    int n = 0;
    while (n < SAVED && saved[n].ssid[0]) n++;
    return n;
}

static int saved_find(const char *name) {
    for (int i = 0; i < saved_count(); i++)
        if (!strcmp(saved[i].ssid, name)) return i;
    return -1;
}

static void saved_store(void) {
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "saved", saved, sizeof saved);
    nvs_commit(h);
    nvs_close(h);
}

// Flash data is not trusted: each string ends in the array, no empty entry before a full one.
static void saved_load(void) {
    nvs_handle_t h;
    size_t len = sizeof saved;
    memset(saved, 0, sizeof saved);
    if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_blob(h, "saved", saved, &len) != ESP_OK || len != sizeof saved) memset(saved, 0, sizeof saved);
    nvs_close(h);
    int n = 0;
    for (int i = 0; i < SAVED; i++) {
        saved[i].ssid[32] = 0, saved[i].pass[64] = 0;
        if (saved[i].ssid[0]) saved[n++] = saved[i];
    }
    memset(saved + n, 0, sizeof saved[0] * (size_t)(SAVED - n));
}

// The network with a connection goes first.
static void saved_put(const char *name, const char *password) {
    int i = saved_find(name);
    int last = i >= 0 ? i : saved_count() < SAVED ? saved_count() : SAVED - 1;
    memmove(saved + 1, saved, sizeof saved[0] * (size_t)last);
    snprintf(saved[0].ssid, sizeof saved[0].ssid, "%s", name);
    snprintf(saved[0].pass, sizeof saved[0].pass, "%s", password);
    saved_store();
}

// Call with the lock.
static void try_network(const char *name, const char *password) {
    wifi_config_t c = {0};
    snprintf((char *)c.sta.ssid, sizeof c.sta.ssid, "%s", name);
    snprintf((char *)c.sta.password, sizeof c.sta.password, "%s", password);
    c.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    snprintf(ssid, sizeof ssid, "%s", name);
    snprintf(pass, sizeof pass, "%s", password);
    state = CONNECTING, joined = false, tried_at = esp_timer_get_time() / 1000;
    ESP_LOGI(TAG, "connecting to %s (saved networks: %d)", name, saved_count());
    if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK || esp_wifi_connect() != ESP_OK) state = RETRY;
}

// The same network again; a new network NEW_TRIES times, then the saved networks one after the other.
static void on_retry(void *arg) {
    xSemaphoreTake(lock, portMAX_DELAY);
    int n = saved_count();
    if (state != RETRY) {
    } else if ((attempt < 0 && ++new_fails < NEW_TRIES) || (attempt >= 0 && n < 2) || n == 0) {
        state = CONNECTING, joined = false, tried_at = esp_timer_get_time() / 1000;
        if (esp_wifi_connect() != ESP_OK) state = RETRY;
    } else {
        attempt = attempt < 0 ? 0 : (attempt + 1) % n;
        try_network(saved[attempt].ssid, saved[attempt].pass);
    }
    xSemaphoreGive(lock);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        xSemaphoreTake(lock, portMAX_DELAY);
        if (saved_count() && state == OFF) attempt = 0, try_network(saved[0].ssid, saved[0].pass);
        xSemaphoreGive(lock);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (state == OFF) return;
        int r = d->reason;
        ESP_LOGW(TAG, "disconnected, reason %d", r);
        xSemaphoreTake(lock, portMAX_DELAY);
        reason = r;
        auth_failed = r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                      r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_EXPIRE ||
                      r == WIFI_REASON_MIC_FAILURE;
        state = RETRY, retry_at = esp_timer_get_time() / 1000 + DM_WIFI_RETRY_S * 1000;
        xSemaphoreGive(lock);
        esp_timer_stop(retry);
        esp_timer_start_once(retry, DM_WIFI_RETRY_S * 1000000LL);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        xSemaphoreTake(lock, portMAX_DELAY);
        joined = true;
        xSemaphoreGive(lock);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = MAX_NETWORKS;
        wifi_ap_record_t aps[MAX_NETWORKS];
        if (esp_wifi_scan_get_ap_records(&n, aps) != ESP_OK) n = 0;
        xSemaphoreTake(lock, portMAX_DELAY);
        size_t o = 0;
        networks[0] = 0;
        for (int i = 0; i < n; i++) {
            const char *name = (const char *)aps[i].ssid;
            bool dup = false;
            for (int j = 0; j < i && !dup; j++) dup = !strcmp(name, (const char *)aps[j].ssid);
            if (!name[0] || dup || strchr(name, '\n')) continue;  // hidden, the same network twice, or not a name
            o += (size_t)snprintf(networks + o, sizeof networks - o, "%s%s", o ? "\n" : "", name);
            if (o >= sizeof networks) break;
        }
        scan_done = true;
        xSemaphoreGive(lock);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        xSemaphoreTake(lock, portMAX_DELAY);
        snprintf(ip, sizeof ip, IPSTR, IP2STR(&e->ip_info.ip));
        state = UP, auth_failed = false, attempt = 0, new_fails = 0;
        saved_put(ssid, pass);
        xSemaphoreGive(lock);
        ESP_LOGI(TAG, "web page: http://%s", ip);
        start_server();
    }
}

static void wifi_on(void) {
    if (!started && esp_wifi_start() == ESP_OK) started = true;
}

void net_start(const web_platform *w) {
    web_init(w);
    lock = xSemaphoreCreateMutex();
    const esp_timer_create_args_t t = {.callback = on_retry, .name = "wifi_retry"};
    ESP_ERROR_CHECK(esp_timer_create(&t, &retry));
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t *netif = esp_netif_create_default_wifi_sta();
    esp_netif_set_hostname(netif, DM_HOSTNAME);
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    saved_load();
    // Once: the network that an older firmware kept in the driver becomes a saved network.
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) {
        char name[33], password[65];
        snprintf(name, sizeof name, "%.32s", (const char *)c.sta.ssid);
        snprintf(password, sizeof password, "%.64s", (const char *)c.sta.password);
        if (!saved_count()) saved_put(name, password);
        wifi_config_t empty = {0};
        esp_wifi_set_config(WIFI_IF_STA, &empty);
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    // Wi-Fi stays off (no power) until a network is saved or chosen.
    if (saved_count()) wifi_on();
}

void net_scan(void) {
    wifi_on();
    xSemaphoreTake(lock, portMAX_DELAY);
    scan_done = false;
    xSemaphoreGive(lock);
    if (esp_wifi_scan_start(NULL, false) != ESP_OK) {
        xSemaphoreTake(lock, portMAX_DELAY);
        networks[0] = 0, scan_done = true;
        xSemaphoreGive(lock);
    }
}

bool net_networks(char *buf, size_t cap) {
    xSemaphoreTake(lock, portMAX_DELAY);
    bool done = scan_done;
    if (done) snprintf(buf, cap, "%s", networks);
    xSemaphoreGive(lock);
    return done;
}

bool net_saved(const char *name) {
    xSemaphoreTake(lock, portMAX_DELAY);
    bool s = saved_find(name) >= 0 && !(auth_failed && !strcmp(name, ssid));
    xSemaphoreGive(lock);
    return s;
}

void net_connect(const char *name, const char *password) {
    esp_timer_stop(retry);
    xSemaphoreTake(lock, portMAX_DELAY);
    state = CONNECTING;  // STA_START does not try a saved network now
    xSemaphoreGive(lock);
    wifi_on();
    esp_wifi_disconnect();
    xSemaphoreTake(lock, portMAX_DELAY);
    int i = saved_find(name);
    attempt = password || i < 0 ? -1 : i, new_fails = 0, auth_failed = false;
    char p[65];
    snprintf(p, sizeof p, "%s", password ? password : i >= 0 ? saved[i].pass : "");
    try_network(name, p);
    xSemaphoreGive(lock);
}

void net_forget(void) {
    esp_timer_stop(retry);
    esp_wifi_disconnect();
    xSemaphoreTake(lock, portMAX_DELAY);
    int i = saved_find(ssid);
    if (i >= 0) {
        memmove(saved + i, saved + i + 1, sizeof saved[0] * (size_t)(SAVED - 1 - i));
        memset(saved + SAVED - 1, 0, sizeof saved[0]);
        saved_store();
    }
    bool more = saved_count() > 0;
    state = OFF, auth_failed = false;
    if (more) attempt = 0, try_network(saved[0].ssid, saved[0].pass);
    xSemaphoreGive(lock);
    if (!more && started && esp_wifi_stop() == ESP_OK) started = false;
}

static const char *reason_text(int r) {
    if (auth_failed) return "The password is wrong.";
    switch (r) {
    case WIFI_REASON_NO_AP_FOUND: return "Network not found. Check the name and the distance.";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD: return "The security of the network does not agree. Check the password.";
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    case WIFI_REASON_BEACON_TIMEOUT:
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_CONNECTION_FAIL: return "The signal is too weak.";
    case WIFI_REASON_ASSOC_TOOMANY: return "The router has too many devices.";
    default: return NULL;
    }
}

int net_status(char *buf, size_t cap) {
    xSemaphoreTake(lock, portMAX_DELAY);
    int64_t now = esp_timer_get_time() / 1000;
    int r = MENU_WIFI_BUSY;
    char tries[24] = "";
    if (attempt < 0) snprintf(tries, sizeof tries, "\nTry %d.", new_fails + 1);  // without saved networks: no end
    if (state == OFF) {
        snprintf(buf, cap, "Not connected.\nChoose a network.");
        r = MENU_WIFI_OFF;
    } else if (state == CONNECTING) {
        snprintf(buf, cap, "Connecting to %s\n%s (%d s)%s", ssid,
                 joined ? "Getting an IP address…" : "Looking for the network…", (int)((now - tried_at) / 1000), tries);
    } else if (state == RETRY) {
        const char *why = reason_text(reason);
        char code[32];
        if (!why) snprintf(code, sizeof code, "Error %d of Wi-Fi.", reason), why = code;
        int wait = (int)((retry_at - now + 999) / 1000);
        bool next = attempt < 0 && new_fails + 1 >= NEW_TRIES && saved_count();  // on_retry goes to the saved networks
        snprintf(buf, cap, "No connection to %s.\n%s\n%s in %d s.", ssid, why,
                 next ? "The saved networks" : "Next try", wait > 0 ? wait : 0);
        r = MENU_WIFI_FAILED;
    } else {
        snprintf(buf, cap, "Connected to %s.\n\nWeb page:\nhttp://%s\nhttp://%s.local", ssid, ip, DM_HOSTNAME);
        r = MENU_WIFI_UP;
    }
    xSemaphoreGive(lock);
    return r;
}

bool net_address(char *buf, size_t cap) {
    xSemaphoreTake(lock, portMAX_DELAY);
    bool up = state == UP;
    if (up) snprintf(buf, cap, "http://%s", ip);
    xSemaphoreGive(lock);
    return up;
}
