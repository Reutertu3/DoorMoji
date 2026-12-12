#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mdns.h"

#define MAX_NETWORKS 10

static const char *TAG = "net";
static SemaphoreHandle_t lock;  // the strings below: the event task writes, the menu reads
static enum { OFF, CONNECTING, RETRY, UP } state;
static bool started, auth_failed, scan_done = true;
static char ssid[33], ip[16], networks[MAX_NETWORKS * 34];
static esp_timer_handle_t retry;
static httpd_handle_t server;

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
    httpd_uri_t get = {.uri = "/*", .method = HTTP_GET, .handler = handle};
    httpd_uri_t post = {.uri = "/*", .method = HTTP_POST, .handler = handle};
    httpd_register_uri_handler(server, &get);
    httpd_register_uri_handler(server, &post);

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(DM_HOSTNAME);
        mdns_instance_name_set(DM_NAME);
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
}

// --- Wi-Fi -----------------------------------------------------------------------------------------------------

static void set_state(int s) {
    xSemaphoreTake(lock, portMAX_DELAY);
    state = s;
    xSemaphoreGive(lock);
}

static void on_retry(void *arg) {
    if (state == RETRY) esp_wifi_connect();
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        wifi_config_t c;
        if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) {
            xSemaphoreTake(lock, portMAX_DELAY);
            snprintf(ssid, sizeof ssid, "%s", (const char *)c.sta.ssid);
            state = CONNECTING;
            xSemaphoreGive(lock);
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d = data;
        if (state == OFF) return;
        int r = d->reason;
        auth_failed = r == WIFI_REASON_AUTH_FAIL || r == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
                      r == WIFI_REASON_HANDSHAKE_TIMEOUT || r == WIFI_REASON_AUTH_EXPIRE;
        ESP_LOGW(TAG, "disconnected, reason %d", r);
        set_state(RETRY);
        esp_timer_stop(retry);
        esp_timer_start_once(retry, DM_WIFI_RETRY_S * 1000000LL);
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
        state = UP, auth_failed = false;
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
    // Wi-Fi stays off (no power) until a network is set.
    wifi_config_t c;
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0]) wifi_on();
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

void net_connect(const char *name, const char *password) {
    wifi_config_t c = {0};
    snprintf((char *)c.sta.ssid, sizeof c.sta.ssid, "%s", name);
    snprintf((char *)c.sta.password, sizeof c.sta.password, "%s", password);
    c.sta.threshold.authmode = password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    c.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    wifi_on();
    esp_timer_stop(retry);
    xSemaphoreTake(lock, portMAX_DELAY);
    snprintf(ssid, sizeof ssid, "%s", name);
    state = CONNECTING, auth_failed = false;
    xSemaphoreGive(lock);
    esp_wifi_disconnect();
    if (esp_wifi_set_config(WIFI_IF_STA, &c) != ESP_OK || esp_wifi_connect() != ESP_OK) set_state(RETRY);
}

void net_forget(void) {
    set_state(OFF);
    esp_timer_stop(retry);
    esp_wifi_disconnect();
    wifi_config_t c = {0};
    esp_wifi_set_config(WIFI_IF_STA, &c);
    if (started && esp_wifi_stop() == ESP_OK) started = false;
}

void net_status(char *buf, size_t cap) {
    xSemaphoreTake(lock, portMAX_DELAY);
    if (state == OFF) snprintf(buf, cap, "Not connected.\nChoose a network.");
    else if (state == CONNECTING) snprintf(buf, cap, "Connecting to %s…", ssid);
    else if (state == RETRY)
        snprintf(buf, cap, "No connection to %s.\n%s", ssid, auth_failed ? "Check the password." : "Trying again.");
    else snprintf(buf, cap, "Connected to %s.\n\nWeb page:\nhttp://%s\nhttp://%s.local", ssid, ip, DM_HOSTNAME);
    xSemaphoreGive(lock);
}

bool net_address(char *buf, size_t cap) {
    xSemaphoreTake(lock, portMAX_DELAY);
    bool up = state == UP;
    if (up) snprintf(buf, cap, "http://%s", ip);
    xSemaphoreGive(lock);
    return up;
}
