// DoorMoji simulator: an 800 x 480 window that does what the device does. DoorMoji Studio connects over TCP
// (the desktop build, or the Android emulator at 10.0.2.2) in place of Bluetooth.
//
//   doormoji-sim [--port 7777] [--store FILE] [--shot FILE.ppm] [--menu]
//
// The mouse is the touch screen: hold the button for 1 s to open the menu. --menu opens it at start.
// --shot writes the screen to a PPM file after each message: the end-to-end test compares it.
#include <SDL2/SDL.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "content.h"
#include "menu.h"
#include "lvgl.h"
#include "proto.h"

static const char *store_path = "doormoji-sim.bin", *shot_path;
static int client = -1, port = 7777;

static uint32_t ticks(void) { return SDL_GetTicks(); }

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

// The store of the device keeps the last text or image: here a file with the type byte and the payload.
static void store_save(uint8_t type, const uint8_t *p, uint32_t len) {
    FILE *f = fopen(store_path, "wb");
    if (!f) return;
    fputc(type, f);
    fwrite(p, 1, len, f);
    fclose(f);
}

static void store_load(void) {
    FILE *f = fopen(store_path, "rb");
    if (!f) return;
    static uint8_t buf[DM_MAX_PAYLOAD + 1];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    if (n > 1) content_apply(buf[0], buf + 1, (uint32_t)n - 1);
}

static void menu_save(const menu_settings *m) { printf("settings: brightness %u, sleep %u\n", m->brightness, m->sleep); }

static void menu_show(const uint8_t *p, uint32_t len) {
    if (content_apply(DM_TEXT, p, len) == DM_OK) store_save(DM_TEXT, p, len);
}

static void menu_status(char *buf, size_t cap) {
    snprintf(buf, cap, "Simulator, TCP 127.0.0.1:%d\nDoorMoji Studio: %s", port,
             client >= 0 ? "connected" : "not connected");
}

static void on_message(void *ctx, int status, uint8_t type, uint8_t *p, uint32_t len) {
    (void)ctx;
    if (status == DM_OK) {
        if (type == DM_BRIGHTNESS && len == 1) {
            menu_brightness(p[0]);
        } else {
            status = content_apply(type, p, len);
            if (status == DM_OK) store_save(type, p, len);
        }
    }
    free(p);
    printf("message 0x%02x, %u bytes: status %d\n", type, len, status);
    fflush(stdout);
    uint8_t r[12];
    if (client >= 0) send(client, r, dm_result_frame(r, (uint8_t)status), MSG_NOSIGNAL);
    shot();
}

int main(int argc, char **argv) {
    bool open_menu = false;
    for (int i = 1; i < argc; i += 2) {
        if (!strcmp(argv[i], "--menu")) open_menu = true, i--;
        else if (i + 1 == argc) return fprintf(stderr, "%s needs a value\n", argv[i]), 2;
        else if (!strcmp(argv[i], "--port")) port = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--store")) store_path = argv[i + 1];
        else if (!strcmp(argv[i], "--shot")) shot_path = argv[i + 1];
        else return fprintf(stderr, "usage: %s [--port N] [--store FILE] [--shot FILE.ppm] [--menu]\n", argv[0]), 2;
    }
    lv_init();
    lv_tick_set_cb(ticks);
    lv_display_t *disp = lv_sdl_window_create(DM_WIDTH, DM_HEIGHT);
    lv_sdl_window_set_title(disp, "DoorMoji simulator");
    lv_sdl_mouse_create();
    content_init();
    static const menu_platform plat = {brightness, menu_save, menu_show, menu_status};
    menu_init(&plat, (menu_settings){.brightness = 255});
    store_load();
    if (open_menu) menu_open();
    shot();

    // Loopback only: the simulator has no pairing. The Android emulator reaches it as 10.0.2.2.
    int srv = socket(AF_INET, SOCK_STREAM, 0), one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (bind(srv, (struct sockaddr *)&a, sizeof a) || listen(srv, 1)) return perror("bind"), 1;
    fcntl(srv, F_SETFL, O_NONBLOCK);
    printf("DoorMoji simulator on 127.0.0.1:%d\n", port);
    fflush(stdout);

    dm_parser parser;
    dm_parser_init(&parser, on_message, NULL);
    static uint8_t buf[4096];
    for (;;) {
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
        uint32_t wait = lv_timer_handler();
        SDL_Delay(wait > 10 ? 10 : wait);
    }
}
