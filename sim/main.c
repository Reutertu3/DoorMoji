// DoorMoji simulator: an 800 x 480 window that does what the device does. DoorMoji Studio connects over TCP
// (the desktop build, or the Android emulator at 10.0.2.2) in place of Bluetooth.
//
//   doormoji-sim [--port 7777] [--web-port 8780] [--store FILE] [--settings FILE] [--sequence FILE]
//                [--shot FILE.ppm] [--menu] [--record FILE.mkv [--fps N] [--length MS] [--touch FILE]]
//
// The mouse is the touch screen: hold the button for 1 s to open the menu. --menu opens it at start.
// The web page of the display is at http://127.0.0.1:8780 (web.c). Wi-Fi is simulated: any network, a password
// of 8 or more characters connects.
// --shot writes the screen to a PPM file after each new content (from the phone, the web page or the menu).
// --record writes each frame to a lossless video (ffmpeg, FFV1) at N frames per second (default 60). The clock of
// LVGL then counts frames, not real time, so no frame is lost; it never runs ahead of the real time. Each message
// prints "rec MS TYPE" with the time in the video. --touch FILE: lines "MS X Y HOLD_MS", touches at video times in
// place of the mouse. --length MS ends the recording and the simulator.
#define _GNU_SOURCE  // strcasestr
#include <SDL2/SDL.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "content.h"
#include "demo.h"
#include "menu.h"
#include "lvgl.h"
#include "player.h"
#include "preset.h"
#include "proto.h"
#include "seq.h"
#include "web.h"

static const char *store_path = "doormoji-sim.bin", *settings_path = "doormoji-sim.settings", *shot_path;
static const char *seq_path = "doormoji-sim.seq", *studio_path;
static int seq_fd = -1;
static int client = -1, port = 7777, web_port = 8780;

static FILE *rec;
static uint32_t rec_ms;  // the time in the video

static uint32_t ticks(void) { return rec ? rec_ms : SDL_GetTicks(); }

static void rec_frame(void) {
    lv_draw_buf_t *b = lv_display_get_buf_active(NULL);
    for (int y = 0; b && y < DM_HEIGHT; y++) fwrite(b->data + (size_t)y * b->header.stride, 2, DM_WIDTH, rec);
}

static struct touch { uint32_t at, hold; int32_t x, y; } touches[256];
static int n_touches;

static void touch_read(lv_indev_t *i, lv_indev_data_t *d) {
    (void)i;
    static lv_point_t last;
    d->state = LV_INDEV_STATE_RELEASED;
    for (int k = 0; k < n_touches; k++)
        if (rec_ms >= touches[k].at && rec_ms < touches[k].at + touches[k].hold)
            last = (lv_point_t){touches[k].x, touches[k].y}, d->state = LV_INDEV_STATE_PRESSED;
    d->point = last;
}

static void brightness(uint8_t level) {
    // The backlight: a black layer above all.
    lv_obj_set_style_bg_color(lv_layer_sys(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_layer_sys(), (lv_opa_t)(255 - level), 0);
}

static void shot(void) {
    if (!shot_path) return;
    lv_refr_now(NULL);
    lv_draw_buf_t *b = lv_display_get_buf_active(NULL);
    FILE *f = fopen(shot_path, "wb");
    if (!b || !f) return;
    fprintf(f, "P6\n%d %d\n255\n", DM_WIDTH, DM_HEIGHT);
    for (int y = 0; y < DM_HEIGHT; y++) {
        const uint16_t *row = (const uint16_t *)(b->data + (size_t)y * b->header.stride);
        for (int x = 0; x < DM_WIDTH; x++) {
            uint16_t c = row[x];
            uint8_t px[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63),
                             (uint8_t)((c & 31) * 255 / 31)};
            fwrite(px, 1, 3, f);
        }
    }
    fclose(f);
}

// The store of the device keeps the last text or image: here a file with the type byte and the payload. Bit 7 of
// the type byte: a quick status from the menu (menu_allow_tap).
static void store_save(uint8_t type, const uint8_t *p, uint32_t len, bool tap) {
    FILE *f = fopen(store_path, "wb");
    if (!f) return;
    fputc(type | (tap ? 0x80 : 0), f);
    fwrite(p, 1, len, f);
    fclose(f);
}

static bool store_load(void) {
    FILE *f = fopen(store_path, "rb");
    if (!f) return false;
    static uint8_t buf[DM_MAX_PAYLOAD + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    bool ok = n > 1 && content_apply(buf[0] & 0x7F, buf + 1, (uint32_t)n - 1) == DM_OK;
    menu_allow_tap(ok && buf[0] & 0x80);
    return ok;
}

// The "sequence" partition of the device: a file of 8 MB. Bytes that the file does not have yet read as erased.
static bool seq_read(uint32_t off, void *buf, uint32_t n) {
    ssize_t got = pread(seq_fd, buf, n, off);
    if (got < 0) return false;
    memset((uint8_t *)buf + got, 0xFF, n - (size_t)got);
    return true;
}

static bool seq_write(uint32_t off, const void *buf, uint32_t n) {
    // As NOR flash: a write can only clear bits.
    uint8_t *old = malloc(n ? n : 1);
    if (!old || !seq_read(off, old, n)) return free(old), false;
    for (uint32_t i = 0; i < n; i++) old[i] &= ((const uint8_t *)buf)[i];
    bool ok = pwrite(seq_fd, old, n, off) == (ssize_t)n;
    free(old);
    return ok;
}

static bool seq_erase(uint32_t off, uint32_t n) {
    uint8_t ff[4096];
    memset(ff, 0xFF, sizeof ff);
    for (uint32_t at = 0; at < n; at += sizeof ff)
        if (pwrite(seq_fd, ff, sizeof ff, off + at) != (ssize_t)sizeof ff) return false;
    return true;
}

// A recording is the same each time: a fixed random order.
static uint32_t seed(void) { return rec ? 0x2545F491u : (uint32_t)SDL_GetPerformanceCounter() | 1; }

// The settings stay in a file, as in the NVS of the device.
static void menu_save(const menu_settings *m) {
    FILE *f = fopen(settings_path, "wb");
    if (f) fwrite(m, sizeof *m, 1, f), fclose(f);
    printf("settings: brightness %u, sleep %u, PIN %s\n", m->brightness, m->sleep,
           strcmp(m->pin, DM_DEFAULT_PIN) ? "changed" : "default");
    fflush(stdout);
}

static void menu_show(uint8_t type, const uint8_t *p, uint32_t len) {
    player_stop();
    if (content_apply(type, p, len) == DM_OK)
        dm_seq_deactivate(), store_save(type, p, len, true), menu_allow_tap(true), shot();
}

// Bluetooth is simulated: a counter of paired phones and the end of the pairing window.
static int sim_bonds = 1;
static char dev_name[DM_NAME_MAX + 1] = DM_NAME;
static uint32_t window_end = DM_PAIRING_WINDOW_S * 1000u;

static void menu_status(char *buf, size_t cap) {
    int left = (int)((int32_t)(window_end - lv_tick_get()) / 1000);
    char sequence[100] = "";
    if (player_status(sequence, sizeof sequence - 1)) strcat(sequence, "\n");
    snprintf(buf, cap, "Name: %s\n%sSimulator, TCP 127.0.0.1:%d\nDoorMoji Studio: %s\nPaired phones: %d\nNew pairing: %s",
             dev_name, sequence, port, client >= 0 ? "connected" : "not connected", sim_bonds,
             !sim_bonds ? "open (no phone paired)" : left > 0 ? "open" : "closed");
}

static void menu_forget(void) {
    sim_bonds = 0;
    puts("bluetooth: all phones forgotten");
    fflush(stdout);
}

// The panel of the simulator has no drift: the values only go to the log.
static void calibrate(const dm_calib *c) {
    printf("colour: saturation %u, contrast %u, gamma %u, red %u, green %u, blue %u\n", c->saturation, c->contrast,
           c->gamma, c->red, c->green, c->blue);
    fflush(stdout);
}

static void menu_allow(void) {
    window_end = lv_tick_get() + DM_PAIRING_WINDOW_S * 1000u;
    puts("bluetooth: pairing window open");
    fflush(stdout);
}

static menu_settings settings_load(void) {
    const menu_settings d = {.brightness = 255, .sleep = DM_DEFAULT_SLEEP, .pin = DM_DEFAULT_PIN, .grace = DM_DEFAULT_PIN_GRACE, .tap = DM_TAP_NEXT_STATUS, .menu_close = DM_DEFAULT_MENU_CLOSE, .calib = DM_CALIB_NEUTRAL};
    menu_settings s = d;
    FILE *f = fopen(settings_path, "rb");
    if (f) {
        if (fread(&s, sizeof s, 1, f) != 1) s = d;
        s.pin[DM_PIN_MAX] = 0;  // menu_init checks the rest
        fclose(f);
    }
    return s;
}

// Wi-Fi: a fixed list of networks and the hidden network "Attic"; a scan takes 1.5 s, a connection 2 s. A password
// of 8 or more characters connects; the networks with a connection are saved (in memory) as on the display.
static uint32_t scan_at, connect_at;
static char wifi_ssid[33], wifi_pass[65], saved[5][33 + 65];
static enum { WIFI_OFF, WIFI_CONNECTING, WIFI_FAILED, WIFI_UP } wifi;

static void wifi_scan(void) { scan_at = lv_tick_get(); }

static bool wifi_networks(char *buf, size_t cap) {
    if (lv_tick_elaps(scan_at) < 1500) return false;
    snprintf(buf, cap, "Home\nHome 5G\nNeighbour\nCafé free Wi-Fi");
    return true;
}

static char *saved_entry(const char *ssid) {
    for (int i = 0; i < 5; i++)
        if (saved[i][0] && !strcmp(saved[i], ssid)) return saved[i];
    return NULL;
}

static bool wifi_saved(const char *ssid) { return saved_entry(ssid) && !(wifi == WIFI_FAILED && !strcmp(ssid, wifi_ssid)); }

static void wifi_connect(const char *ssid, const char *password) {
    const char *s = saved_entry(ssid);
    snprintf(wifi_ssid, sizeof wifi_ssid, "%s", ssid);
    snprintf(wifi_pass, sizeof wifi_pass, "%s", password ? password : s ? s + 33 : "");
    wifi = WIFI_CONNECTING;
    connect_at = lv_tick_get();
}

static void wifi_forget(void) {
    char *s = saved_entry(wifi_ssid);
    if (s) s[0] = 0;
    wifi = WIFI_OFF;
}

static int wifi_status(char *buf, size_t cap) {
    char line[36];
    snprintf(line, sizeof line, "\n%s\n", wifi_ssid);
    bool found = strstr("\nHome\nHome 5G\nNeighbour\nCafé free Wi-Fi\nAttic\n", line);
    uint32_t t = lv_tick_elaps(connect_at);
    if (wifi == WIFI_CONNECTING && t > 1000 && (!found || strlen(wifi_pass) < 8)) wifi = WIFI_FAILED;
    if (wifi == WIFI_CONNECTING && t > 2000) {
        wifi = WIFI_UP;
        char *s = saved_entry(wifi_ssid);
        for (int i = 0; !s && i < 5; i++) s = saved[i][0] ? NULL : saved[i];
        if (s) snprintf(s, 33, "%s", wifi_ssid), snprintf(s + 33, 65, "%s", wifi_pass);
    }
    if (wifi == WIFI_OFF) snprintf(buf, cap, "Not connected.\nChoose a network.");
    else if (wifi == WIFI_FAILED)
        snprintf(buf, cap, "No connection to %s.\n%s", wifi_ssid,
                 found ? "The password is wrong." : "Network not found. Check the name and the distance.");
    else if (wifi == WIFI_CONNECTING)
        snprintf(buf, cap, "Connecting to %s\n%s (%u s)\nTry 1.", wifi_ssid,
                 t > 1000 ? "Getting an IP address…" : "Looking for the network…", (unsigned)(t / 1000));
    else snprintf(buf, cap, "Connected to %s.\n\nWeb page:\nhttp://127.0.0.1:%d", wifi_ssid, web_port);
    return wifi == WIFI_OFF ? MENU_WIFI_OFF : wifi == WIFI_FAILED ? MENU_WIFI_FAILED : wifi == WIFI_UP ? MENU_WIFI_UP : MENU_WIFI_BUSY;
}

// A message from the phone or the web page. Returns a DM_ status.
static int apply(uint8_t type, const uint8_t *p, uint32_t len) {
    if (rec) printf("rec %u %u\n", rec_ms, type), fflush(stdout);
    if (type == DM_BRIGHTNESS && len == 1) {
        menu_brightness(p[0]);
        return DM_OK;
    }
    if (type == DM_PIN) return menu_set_pin(p, len);
    if (type == DM_RENAME) {
        int status = dm_name_check(p, len);
        if (status == DM_OK) memcpy(dev_name, p, len), dev_name[len] = 0, printf("bluetooth: name %s\n", dev_name);
        return status;
    }
    if (type == DM_CALIB) {
        dm_calib c;
        if (!dm_calib_parse(p, len, &c)) return DM_ERR_FORMAT;
        menu_calibrate(&c);
        return DM_OK;
    }
    if (type == DM_PRESET) {
        int status = dm_preset_set(p, len);
        if (status == DM_OK) menu_presets_changed();
        return status;
    }
    if (type == DM_SEQ_BEGIN) return player_stop(), dm_seq_begin(p, len);
    if (type == DM_SEQ_STEP) return dm_seq_add(p, len);
    if (type == DM_SEQ_END) {
        int status = dm_seq_end(p, len);
        if (status == DM_OK) status = player_start(seed());
        if (status == DM_OK) menu_allow_tap(false), shot();
        return status;
    }
    if (type != DM_TEXT && type != DM_IMAGE && type != DM_EFFECT) return DM_ERR_FORMAT;
    player_stop();
    int status = content_apply(type, p, len);
    if (status == DM_OK) dm_seq_deactivate(), store_save(type, p, len, false), menu_allow_tap(false), shot();
    return status;
}

static void web_random(uint8_t *b, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(b, 1, n, f) != n) abort();  // no session without a random token
    fclose(f);
}

static void on_message(void *ctx, int status, uint8_t type, uint8_t *p, uint32_t len) {
    (void)ctx;
    if (status == DM_OK) status = apply(type, p, len);
    free(p);
    printf("message 0x%02x, %u bytes: status %d\n", type, len, status);
    fflush(stdout);
    uint8_t r[12];
    if (client >= 0) send(client, r, dm_result_frame(r, (uint8_t)status), MSG_NOSIGNAL);
}

// The value of an HTTP header (lower-case name with colon) into out; empty when it is missing.
static void header(const char *head, const char *name, char *out, size_t cap) {
    const char *h = strcasestr(head, name);
    out[0] = 0;
    if (!h) return;
    h += strlen(name);
    while (*h == ' ') h++;
    snprintf(out, cap, "%.*s", (int)strcspn(h, "\r\n"), h);
}

static void send_all(int c, const void *p, size_t n) {
    for (const char *q = p; n;) {
        ssize_t w = send(c, q, n, MSG_NOSIGNAL);
        if (w <= 0) return;
        q += w, n -= (size_t)w;
    }
}

// /studio/: the image of the partition "studio" (--studio FILE), as net.c serves it.
static bool studio_serve(int c, const char *uri) {
    if (strncmp(uri, "/studio", 7)) return false;
    static uint8_t *img;
    static long size;
    FILE *f = img || !studio_path ? NULL : fopen(studio_path, "rb");
    if (f && !fseek(f, 0, SEEK_END) && (size = ftell(f)) > 0 && (img = malloc((size_t)size))) {
        rewind(f);
        if (fread(img, 1, (size_t)size, f) != (size_t)size) free(img), img = NULL;
    }
    if (f) fclose(f);
    web_asset a;
    char out[256];
    int n;
    bool ok = false;
    if (uri[7] != '/') n = snprintf(out, sizeof out, "HTTP/1.1 302 Found\r\nLocation: /studio/\r\nConnection: close\r\n\r\n");
    else if (!img || !web_asset_find(img, (size_t)size, (uint32_t)size, uri + 8, &a))
        n = snprintf(out, sizeof out, "HTTP/1.1 404 Not Found\r\nConnection: close\r\n\r\n");
    else
        ok = true, n = snprintf(out, sizeof out, "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Encoding: gzip\r\n"
                     "Content-Length: %lu\r\nConnection: close\r\n\r\n", a.type, (unsigned long)a.len);
    send_all(c, out, (size_t)n);
    if (ok) send_all(c, img + a.off, a.len);
    printf("web: GET %s: %.3s\n", uri, out + 9);
    fflush(stdout);
    return true;
}

// One HTTP request per connection (Connection: close). Blocks for a short time: the page is on this computer.
static void http_serve(int c) {
    struct timeval tv = {2, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    static char head[8192];
    size_t got = 0;
    char *end = NULL;
    while (!end && got < sizeof head - 1) {
        ssize_t n = recv(c, head + got, sizeof head - 1 - got, 0);
        if (n <= 0) break;
        got += (size_t)n, head[got] = 0;
        end = strstr(head, "\r\n\r\n");
    }
    char method[8], uri[256], value[512];
    if (!end || sscanf(head, "%7s %255s", method, uri) != 2) return (void)close(c);
    if (!strcmp(method, "GET") && studio_serve(c, uri)) return (void)close(c);
    size_t have = got - (size_t)(end + 4 - head);
    header(head, "\ncontent-length:", value, sizeof value);
    size_t len = (size_t)strtoul(value, NULL, 10);
    uint8_t *body = len <= WEB_MAX_BODY ? malloc(len + 1) : NULL;
    if (!body) return (void)(send_all(c, "HTTP/1.1 413 Too Large\r\nConnection: close\r\n\r\n", 47), close(c));
    memcpy(body, end + 4, have < len ? have : len);
    for (size_t at = have; at < len;) {
        ssize_t n = recv(c, body + at, len - at, 0);
        if (n <= 0) break;
        at += (size_t)n;
    }
    char cookie[512];
    header(head, "\ncookie:", cookie, sizeof cookie);
    header(head, "\nx-doormoji:", value, sizeof value);
    static web_response r;
    web_handle(method, uri, cookie, !strcmp(value, "1"), body, len, lv_tick_get(), &r);
    free(body);
    char out[512];
    int n = snprintf(out, sizeof out,
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
                     "%s%s%sConnection: close\r\n\r\n",
                     r.code, r.code == 200 ? "OK" : "Error", r.type, r.len, r.cookie[0] ? "Set-Cookie: " : "",
                     r.cookie, r.cookie[0] ? "\r\n" : "");
    send_all(c, out, (size_t)n);
    send_all(c, r.body, r.len);
    close(c);
    printf("web: %s %s: %d\n", method, uri, r.code);
    fflush(stdout);
}

static int listen_on(int p) {
    int s = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)p), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 4)) return -1;
    fcntl(s, F_SETFL, O_NONBLOCK);
    return s;
}

int main(int argc, char **argv) {
    bool open_menu = false;
    const char *rec_path = NULL, *touch_path = NULL;
    int fps = 60;
    uint32_t length_ms = UINT32_MAX;
    for (int i = 1; i < argc; i += 2) {
        if (!strcmp(argv[i], "--menu")) open_menu = true, i--;
        else if (i + 1 == argc) return fprintf(stderr, "%s needs a value\n", argv[i]), 2;
        else if (!strcmp(argv[i], "--port")) port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--web-port")) web_port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--settings")) settings_path = argv[i + 1];
        else if (!strcmp(argv[i], "--sequence")) seq_path = argv[i + 1];
        else if (!strcmp(argv[i], "--store")) store_path = argv[i + 1];
        else if (!strcmp(argv[i], "--shot")) shot_path = argv[i + 1];
        else if (!strcmp(argv[i], "--studio")) studio_path = argv[i + 1];
        else if (!strcmp(argv[i], "--record")) rec_path = argv[i + 1];
        else if (!strcmp(argv[i], "--fps")) fps = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--length")) length_ms = (uint32_t)atol(argv[i + 1]);
        else if (!strcmp(argv[i], "--touch")) touch_path = argv[i + 1];
        else
            return fprintf(stderr, "usage: %s [--port N] [--web-port N] [--store FILE] [--settings FILE] "
                                   "[--sequence FILE] [--shot FILE.ppm] [--studio studio.bin] [--menu] [--record FILE.mkv [--fps N] [--length MS] [--touch FILE]]\n", argv[0]), 2;
    }
    if (rec_path) {
        if (fps < 1 || fps > 240) return fprintf(stderr, "--fps: 1 to 240\n"), 2;
        char cmd[1024];
        snprintf(cmd, sizeof cmd,
                 "ffmpeg -y -loglevel error -f rawvideo -pix_fmt rgb565le -s %dx%d -r %d -i - -c:v ffv1 '%s'",
                 DM_WIDTH, DM_HEIGHT, fps, rec_path);
        if (!(rec = popen(cmd, "w"))) return perror("ffmpeg"), 1;
    }
    FILE *tf = touch_path ? fopen(touch_path, "r") : NULL;
    if (touch_path && !tf) return perror(touch_path), 1;
    while (tf && n_touches < (int)(sizeof touches / sizeof *touches)) {
        struct touch *t = &touches[n_touches];
        int got = fscanf(tf, "%u %d %d %u", &t->at, &t->x, &t->y, &t->hold);
        if (got == EOF) break;
        if (got != 4) return fprintf(stderr, "%s: line %d: MS X Y HOLD_MS\n", touch_path, n_touches + 1), 2;
        n_touches++;
    }
    if (tf) fclose(tf);
    lv_init();
    lv_tick_set_cb(ticks);
    lv_display_t *disp = lv_sdl_window_create(DM_WIDTH, DM_HEIGHT);
    lv_sdl_window_set_title(disp, "DoorMoji simulator");
    if (touch_path) {
        lv_indev_t *t = lv_indev_create();
        lv_indev_set_type(t, LV_INDEV_TYPE_POINTER);
        lv_indev_set_read_cb(t, touch_read);
    } else lv_sdl_mouse_create();
    content_init();
    static const menu_platform plat = {brightness,  menu_save,     menu_show,     menu_status, menu_forget,
                                       menu_allow,  wifi_scan,     wifi_networks, wifi_saved, wifi_connect, wifi_forget,
                                       wifi_status, calibrate};
    seq_fd = open(seq_path, O_RDWR | O_CREAT, 0644);
    if (seq_fd < 0) return perror(seq_path), 1;
    static const dm_seq_store seq_store = {seq_read, seq_write, seq_erase, 0x800000 - DM_PRESET_AREA};
    dm_preset_init(&seq_store, seq_store.size);
    menu_settings s = settings_load();
    brightness(s.brightness);
    menu_init(&plat, s);
    static const web_platform web = {apply, menu_pin_check, menu_status, menu_get_settings, menu_set_sleep,
                                     menu_forget, menu_allow, web_random};
    web_init(&web);
    dm_seq_init(&seq_store);
    if (player_start(seed()) != DM_OK && !store_load() && dm_demo_install() == DM_OK)
        menu_allow_tap(player_start(seed()) == DM_OK);
    if (open_menu) menu_open();
    shot();

    // Loopback only: the simulator has no pairing. The Android emulator reaches it as 10.0.2.2.
    int srv = listen_on(port), www = listen_on(web_port);
    if (srv < 0 || www < 0) return perror("bind"), 1;
    printf("DoorMoji simulator on 127.0.0.1:%d, web page on http://127.0.0.1:%d\n", port, web_port);
    fflush(stdout);

    dm_parser parser;
    dm_parser_init(&parser, on_message, NULL);
    static uint8_t buf[4096];
    for (;;) {
        int w = accept(www, NULL, NULL);
        if (w >= 0) fcntl(w, F_SETFL, 0), http_serve(w);
        int c = accept(srv, NULL, NULL);
        if (c >= 0) {
            // One phone at a time, as with Bluetooth: a new connection replaces the old one.
            if (client >= 0) close(client);
            client = c;
            fcntl(client, F_SETFL, O_NONBLOCK);
            dm_parser_reset(&parser);
            printf("connected\n");
            fflush(stdout);
        }
        while (client >= 0) {
            ssize_t n = recv(client, buf, sizeof buf, 0);
            if (n > 0) {
                dm_parser_feed(&parser, buf, (size_t)n);
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                close(client);
                client = -1;
                dm_parser_reset(&parser);
                printf("disconnected\n");
                fflush(stdout);
            }
            break;
        }
        if (rec) {
            static uint32_t start, frame;
            if (!start) start = SDL_GetTicks();
            while (SDL_GetTicks() - start < rec_ms) SDL_Delay(1);
            lv_timer_handler();
            rec_frame();
            rec_ms = (uint32_t)((uint64_t)++frame * 1000 / (uint32_t)fps);
            if (rec_ms >= length_ms) return pclose(rec) ? 1 : 0;
            continue;
        }
        uint32_t wait = lv_timer_handler();
        SDL_Delay(wait > 10 ? 10 : wait);
    }
}
