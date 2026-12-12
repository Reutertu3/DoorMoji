// Tests of the frame parser and the image decoder. Run: build/proto-test (or ctest).
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "config.h"
#include "pin.h"
#include "proto.h"
#include "web.h"

static int calls, last_status;
static uint8_t last_type;
static uint32_t last_len;

static void cb(void *ctx, int status, uint8_t type, uint8_t *p, uint32_t len) {
    (void)ctx;
    calls++, last_status = status, last_type = type, last_len = len;
    free(p);
}

// A fake platform for web.c: the real PIN guard, and a record of the last applied message.
static dm_pin_guard web_guard;
static uint32_t web_now;
static int applied_type = -1, slept = -1;
static int fake_apply(uint8_t type, const uint8_t *p, uint32_t len) {
    (void)p, (void)len;
    applied_type = type;
    return DM_OK;
}
static int fake_pin(const char *pin, uint32_t *wait) {
    int r = dm_pin_check(&web_guard, pin, "1234", web_now);
    *wait = dm_pin_wait_ms(&web_guard, web_now);
    return r;
}
static void fake_status(char *b, size_t n) { snprintf(b, n, "Line \"one\"\nLine two"); }
static void fake_settings(menu_settings *s) { *s = (menu_settings){.brightness = 7, .sleep = 2, .pin = "1234"}; }
static void fake_sleep(uint8_t i) { slept = i; }
static void fake_nothing(void) {}
static void fake_random(uint8_t *b, size_t n) { memset(b, 0xAB, n); }

static web_response wr;
static int req(const char *method, const char *uri, const char *cookie, const char *body) {
    web_handle(method, uri, cookie, true, (const uint8_t *)body, body ? strlen(body) : 0, web_now, &wr);
    return wr.code;
}

static size_t frame(uint8_t *out, uint8_t type, const uint8_t *p, uint32_t len) {
    out[0] = 'D', out[1] = 'M', out[2] = type;
    for (int i = 0; i < 4; i++) out[3 + i] = (uint8_t)(len >> (8 * i));
    memcpy(out + 7, p, len);
    uint32_t c = dm_crc32(0, out + 2, 5 + len);
    for (int i = 0; i < 4; i++) out[7 + len + i] = (uint8_t)(c >> (8 * i));
    return 11 + len;
}

int main(void) {
    // The check value of CRC-32 (zlib): the app computes the same.
    assert(dm_crc32(0, (const uint8_t *)"123456789", 9) == 0xCBF43926);

    dm_parser p;
    dm_parser_init(&p, cb, NULL);
    uint8_t buf[256];
    uint8_t text[] = {255, 255, 255, 0, 0, 0, 64, 0, 1, 'H', 'i'};
    size_t n = frame(buf, DM_TEXT, text, sizeof text);

    // Byte by byte, after noise: one message.
    uint8_t noise[] = {'D', 'x', 'M', 0};
    dm_parser_feed(&p, noise, sizeof noise);
    for (size_t i = 0; i < n; i++) dm_parser_feed(&p, buf + i, 1);
    assert(calls == 1 && last_status == DM_OK && last_type == DM_TEXT && last_len == sizeof text);

    // A bad CRC: an error, and the next message is good again.
    buf[n - 1] ^= 1;
    dm_parser_feed(&p, buf, n);
    assert(calls == 2 && last_status == DM_ERR_CRC);
    buf[n - 1] ^= 1;
    dm_parser_feed(&p, buf, n);
    assert(calls == 3 && last_status == DM_OK);

    // Too large: refused at the header, the payload bytes are skipped.
    uint8_t big[11] = {'D', 'M', DM_IMAGE, 0, 0, 0x20, 0};
    dm_parser_feed(&p, big, 7);
    assert(calls == 4 && last_status == DM_ERR_SIZE);

    // The result frame passes its own parser.
    dm_parser_reset(&p);
    uint8_t r[12];
    dm_parser_feed(&p, r, dm_result_frame(r, DM_ERR_BUSY));
    assert(calls == 5 && last_type == DM_RESULT && last_len == 1);

    dm_text t;
    assert(dm_text_parse(text, sizeof text, &t) == DM_OK && t.size == 64 && t.scroll && t.text_len == 2);
    assert(dm_text_parse(text, 5, &t) == DM_ERR_FORMAT);
    // Build is the reverse of parse: the bytes are equal; a too small buffer gives 0.
    uint8_t built[sizeof text];
    assert(dm_text_build(&t, built, sizeof built) == sizeof text && !memcmp(built, text, sizeof text));
    assert(dm_text_build(&t, built, sizeof text - 1) == 0 && dm_text_build(&t, built, 8) == 0);

    // Image: 2 x 1, 2 frames, 2 colours.
    uint8_t raw[] = {255, 0, 0, 0, 0, 255, /* frame 0 */ 100, 0, 0, 1, /* frame 1 */ 200, 0, 1, 0};
    uint8_t img[64] = {2, 0, 1, 0, 2, 0, 2, 0, 9, 9, 9};
    uLongf zn = sizeof img - 11;
    assert(compress(img + 11, &zn, raw, sizeof raw) == Z_OK);
    dm_image im;
    assert(dm_image_decode(img, 11 + (uint32_t)zn, &im) == DM_OK);
    uint16_t delay;
    const uint8_t *f1 = dm_image_frame(&im, 1, &delay);
    assert(delay == 200 && f1[0] == 1 && f1[1] == 0 && im.bg.r == 9);
    free(im.data);

    // An index outside the palette is refused.
    raw[sizeof raw - 1] = 2;
    zn = sizeof img - 11;
    compress(img + 11, &zn, raw, sizeof raw);
    assert(dm_image_decode(img, 11 + (uint32_t)zn, &im) == DM_ERR_FORMAT);

    // Too many pixels for the memory.
    uint8_t huge[11] = {0x20, 3, 0xE0, 1, 100, 0, 1, 0};
    assert(dm_image_decode(huge, 11, &im) == DM_ERR_SIZE);

    // PIN: format, compare, and the lock after the free tries.
    assert(dm_pin_valid("1234") && dm_pin_valid("12345678"));
    assert(!dm_pin_valid("123") && !dm_pin_valid("123456789") && !dm_pin_valid("12a4") && !dm_pin_valid(""));
    dm_pin_guard g = {0};
    uint32_t now = UINT32_MAX - 5000;  // the tick wraps during the test
    assert(dm_pin_check(&g, "1234", "1234", now) == DM_PIN_OK);
    assert(dm_pin_check(&g, "123", "1234", now) == DM_PIN_WRONG);    // a prefix is wrong
    assert(dm_pin_check(&g, "12345", "1234", now) == DM_PIN_WRONG);  // a longer PIN is wrong
    for (int i = 2; i < DM_PIN_FREE_TRIES; i++) assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);
    assert(!dm_pin_wait_ms(&g, now));
    assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);  // the first try over the limit locks
    assert(dm_pin_wait_ms(&g, now) == DM_PIN_LOCK_S * 1000u);
    assert(dm_pin_check(&g, "1234", "1234", now + 1000) == DM_PIN_LOCKED);  // even the correct PIN
    now += DM_PIN_LOCK_S * 1000u;
    assert(!dm_pin_wait_ms(&g, now));
    assert(dm_pin_check(&g, "0000", "1234", now) == DM_PIN_WRONG);
    assert(dm_pin_wait_ms(&g, now) == 2u * DM_PIN_LOCK_S * 1000u);  // double
    for (int i = 0; i < 20; i++) g.locked = false, dm_pin_check(&g, "0000", "1234", now);
    assert(dm_pin_wait_ms(&g, now) == DM_PIN_LOCK_MAX_S * 1000u);  // capped
    g.locked = false;
    assert(dm_pin_check(&g, "1234", "1234", now) == DM_PIN_OK && g.wrong == 0);

    // Web: the page is public; the API needs the header, a login and a valid session cookie.
    static const web_platform wp = {fake_apply, fake_pin, fake_status, fake_settings, fake_sleep, fake_nothing,
                                    fake_nothing, fake_random};
    web_init(&wp);
    web_now = 1000;
    assert(req("GET", "/", NULL, NULL) == 200 && wr.len > 1000 && strstr(wr.body, "<title>DoorMoji</title>"));
    assert(req("GET", "/b612.ttf", NULL, NULL) == 200 && wr.len > 50000 && !strcmp(wr.type, "font/ttf"));
    web_handle("GET", "/api/status", NULL, false, NULL, 0, web_now, &wr);
    assert(wr.code == 403);                                   // no X-DoorMoji header
    assert(req("GET", "/api/status", NULL, NULL) == 401);     // no login
    assert(req("POST", "/api/login", NULL, "0000") == 403);   // wrong PIN
    assert(req("POST", "/api/login", NULL, "123456789") == 403 && !wr.cookie[0]);
    assert(req("POST", "/api/login", NULL, "1234") == 200);
    char cookie[80];
    snprintf(cookie, sizeof cookie, "other=1; %.35s", wr.cookie);  // "dm=" + 32 hex
    assert(!strncmp(wr.cookie, "dm=abababab", 11) && strstr(wr.cookie, "HttpOnly") && strstr(wr.cookie, "SameSite=Strict"));
    assert(req("GET", "/api/status", cookie, NULL) == 200);
    assert(strstr(wr.body, "\"status\":\"Line \\\"one\\\"\\nLine two\"") && strstr(wr.body, "\"sleep\":2"));
    assert(strstr(wr.body, "\"default_pin\":true") && strstr(wr.body, "\"text\":\"Come in\""));
    assert(req("GET", "/api/status", "dm=abababababababababababababababab", NULL) == 200);
    assert(req("GET", "/api/status", "xdm=abababababababababababababababab", NULL) == 401);  // other cookie name
    assert(req("GET", "/api/status", "dm=abababababababababababababababac", NULL) == 401);  // other token
    assert(req("GET", "/api/status", "dm=ababababababababababababababababX", NULL) == 401); // longer token
    assert(req("POST", "/api/send?type=1", cookie, "x") == 200 && applied_type == DM_TEXT && strstr(wr.body, "\"status\":0"));
    assert(req("POST", "/api/send?type=4", cookie, "2580") == 200 && applied_type == DM_PIN);
    assert(req("POST", "/api/send?type=128", cookie, "x") == 400 && req("POST", "/api/send?type=1x", cookie, "x") == 400);
    assert(req("POST", "/api/sleep", cookie, "3") == 200 && slept == 3 && req("POST", "/api/sleep", cookie, "5") == 400);
    web_now += DM_WEB_SESSION_S * 1000u + 1;  // the session ends without requests
    assert(req("GET", "/api/status", cookie, NULL) == 401);
    assert(req("POST", "/api/login", NULL, "1234") == 200 && req("POST", "/api/logout", cookie, "") == 200);
    assert(req("GET", "/api/status", cookie, NULL) == 401);
    // The web login has the lock of the keypad.
    for (int i = 0; i < DM_PIN_FREE_TRIES; i++) assert(req("POST", "/api/login", NULL, "0000") == 403);
    assert(req("POST", "/api/login", NULL, "0000") == 429 && req("POST", "/api/login", NULL, "1234") == 429);

    puts("proto-test: all tests pass");
    return 0;
}
