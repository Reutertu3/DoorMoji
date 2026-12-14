// The web page of the display: one request in, one response out. Platform-neutral: the firmware serves it with
// esp_http_server, the simulator with its own small HTTP loop. Requests must come from one task.
//
// Security: the API needs a login with the menu PIN (the same lock after wrong PINs as the keypad). The session is
// a random token in an HttpOnly, SameSite=Strict cookie. Each API request must have the header "X-DoorMoji: 1":
// a form or a page of another site cannot send it without a CORS preflight, which the display does not answer.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "menu.h"
#include "proto.h"

typedef struct {
    int (*apply)(uint8_t type, const uint8_t *payload, uint32_t len);  // a message of the protocol: a DM_ status
    int (*pin_check)(const char *pin, uint32_t *wait_ms);              // DM_PIN_OK, DM_PIN_WRONG or DM_PIN_LOCKED
    void (*status)(char *buf, size_t cap);
    void (*settings)(menu_settings *out);
    void (*set_sleep)(uint8_t index);
    void (*forget_phones)(void);
    void (*allow_pairing)(void);
    void (*random)(uint8_t *buf, size_t n);
} web_platform;

typedef struct {
    int code;          // HTTP status
    const char *type;  // Content-Type
    const char *body;  // the page, or buf
    size_t len;
    char cookie[96];   // Set-Cookie, or empty
    char buf[2048];
} web_response;

#define WEB_MAX_BODY (DM_MAX_PAYLOAD + 64)

void web_init(const web_platform *p);
// cookie: the Cookie header or NULL. csrf: the request has "X-DoorMoji: 1". now_ms: a ms tick that may wrap.
void web_handle(const char *method, const char *uri, const char *cookie, bool csrf, const uint8_t *body, size_t len,
                uint32_t now_ms, web_response *r);

// The web version of DoorMoji Studio is in the flash partition "studio" (tools/studio_image.py): "DMW1", the file
// count (u32 LE), an ETag (u32 LE), then for each file 40 bytes: the name (32 bytes, NUL-terminated), the offset and
// the length of its gzip data (u32 LE, from the start of the partition).
#define WEB_ASSET_MAX 16
#define WEB_ASSET_HEAD (12 + 40 * WEB_ASSET_MAX)

typedef struct {
    uint32_t off, len, etag;
    const char *type;  // Content-Type
} web_asset;

// head: the first n bytes of the partition, size: the size of the partition. path: the URI after "/studio/" (empty:
// index.html). False when the file is missing or the head is not valid.
bool web_asset_find(const uint8_t *head, size_t n, uint32_t size, const char *path, web_asset *a);
