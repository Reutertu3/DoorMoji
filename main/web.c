#include "web.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pin.h"
#include "preset.h"
#include "proto.h"

extern const char web_page[];
extern const size_t web_page_len;
extern const unsigned char b612_bold_ttf[];  // the font of the display: also the font of the page
extern const size_t b612_bold_ttf_len;

static const web_platform *plat;
static char token[33];  // hex; empty: no session
static uint32_t last_use;

void web_init(const web_platform *p) { plat = p, token[0] = 0; }

// Returns 0, so that a handler can end with "return json(...)".
static int json(web_response *r, int code, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static int json(web_response *r, int code, const char *fmt, ...) {
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(r->buf, sizeof r->buf, fmt, a);
    va_end(a);
    r->code = code, r->type = "application/json", r->body = r->buf;
    r->len = n < 0 ? 0 : (size_t)n < sizeof r->buf ? (size_t)n : sizeof r->buf - 1;
    return 0;
}

// JSON string content of s into out (quotes and control characters escaped).
static void escape(char *out, size_t cap, const char *s) {
    size_t o = 0;
    for (; *s && o + 7 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') out[o++] = '\\', out[o++] = (char)c;
        else if (c == '\n') out[o++] = '\\', out[o++] = 'n';
        else if (c < 0x20) o += (size_t)snprintf(out + o, cap - o, "\\u%04x", c);
        else out[o++] = (char)c;
    }
    out[o] = 0;
}

static uint32_t le32(const uint8_t *p) {
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// One frame of the protocol, as on Bluetooth: the status of the RESULT.
static int frame(const uint8_t *f, size_t n) {
    if (n < DM_HEADER + 4 || f[0] != 'D' || f[1] != 'M') return DM_ERR_FORMAT;
    uint32_t len = le32(f + 3);
    if (len > DM_MAX_FRAME) return DM_ERR_SIZE;
    if (n != DM_HEADER + len + 4) return DM_ERR_FORMAT;
    if (le32(f + DM_HEADER + len) != dm_crc32(dm_crc32(0, f + 2, 5), f + DM_HEADER, len)) return DM_ERR_CRC;
    if (f[2] == DM_RESULT) return DM_ERR_FORMAT;
    return plat->apply(f[2], f + DM_HEADER, len);
}

bool web_asset_find(const uint8_t *h, size_t n, uint32_t size, const char *path, web_asset *a) {
    size_t plen = strcspn(path, "?#");
    if (!plen) path = "index.html", plen = 10;
    if (n < 12 || memcmp(h, "DMW1", 4)) return false;
    uint32_t count = le32(h + 4);
    if (count > WEB_ASSET_MAX || n < 12 + 40 * (size_t)count) return false;
    for (uint32_t i = 0; i < count; i++) {
        const char *name = (const char *)h + 12 + 40 * i;
        if (!memchr(name, 0, 32) || strlen(name) != plen || memcmp(name, path, plen)) continue;
        uint32_t off = le32((const uint8_t *)name + 32), len = le32((const uint8_t *)name + 36);
        if (off > size || len > size - off) return false;
        const char *ext = strrchr(name, '.');
        ext = ext ? ext : "";
        a->off = off, a->len = len, a->etag = le32(h + 8);
        a->type = !strcmp(ext, ".html") ? "text/html; charset=utf-8"
                : !strcmp(ext, ".js")   ? "text/javascript"
                : !strcmp(ext, ".wasm") ? "application/wasm"
                                        : "application/octet-stream";
        return true;
    }
    return false;
}

static bool session_ok(const char *cookie, uint32_t now) {
    if (!token[0] || now - last_use > DM_WEB_SESSION_S * 1000u) {
        token[0] = 0;
        return false;
    }
    const char *c = cookie;
    for (; c && (c = strstr(c, "dm=")); c += 3)
        if (c == cookie || c[-1] == ' ' || c[-1] == ';') break;
    if (!c || strlen(c + 3) < 32) return false;
    unsigned diff = 0;
    for (int i = 0; i < 32; i++) diff |= (unsigned)(c[3 + i] ^ token[i]);
    if (diff || (c[35] && c[35] != ';' && c[35] != ' ')) return false;
    last_use = now;
    return true;
}

static int login(const uint8_t *body, size_t len, uint32_t now, web_response *r) {
    char pin[DM_PIN_MAX + 1] = "";
    if (len <= DM_PIN_MAX) memcpy(pin, body, len);
    uint32_t wait = 0;
    int res = len <= DM_PIN_MAX ? plat->pin_check(pin, &wait) : DM_PIN_WRONG;
    if (res == DM_PIN_OK) {
        uint8_t raw[16];
        plat->random(raw, sizeof raw);
        for (int i = 0; i < 16; i++) snprintf(token + 2 * i, 3, "%02x", raw[i]);
        last_use = now;
        snprintf(r->cookie, sizeof r->cookie, "dm=%s; Path=/; HttpOnly; SameSite=Strict", token);
        return json(r, 200, "{\"ok\":true}");
    }
    if (wait)
        return json(r, 429, "{\"error\":\"Too many wrong PINs. Try again in %lu s.\"}", (unsigned long)((wait + 999) / 1000));
    return json(r, 403, "{\"error\":\"Wrong PIN.\"}");
}

static int status(web_response *r) {
    char text[360], esc[720], list[900] = "";
    menu_settings s;
    plat->status(text, sizeof text);
    escape(esc, sizeof esc, text);
    plat->settings(&s);
    for (unsigned i = 0, o = 0; i < DM_PRESETS; i++) {
        char t[8 * DM_PRESET_LABEL_MAX];
        escape(t, sizeof t, dm_preset_label(i));
        o += (unsigned)snprintf(list + o, sizeof list - o, "%s{\"text\":\"%s\",\"color\":\"#%06lX\"}", i ? "," : "", t,
                                (unsigned long)dm_preset_color(i));
        if (o >= sizeof list) return json(r, 500, "{\"error\":\"Too many quick statuses.\"}");
    }
    return json(r, 200,
         "{\"status\":\"%s\",\"brightness\":%u,\"sleep\":%u,\"default_pin\":%s,\"statuses\":[%s],"
         "\"size\":%d,\"bg\":\"#%06X\"}",
         esc, s.brightness, s.sleep, strcmp(s.pin, DM_DEFAULT_PIN) ? "false" : "true", list, DM_QUICK_STATUS_SIZE,
         DM_QUICK_STATUS_BG);
}

static int handle(const char *method, const char *uri, const char *cookie, bool csrf, const uint8_t *body, size_t len,
                  uint32_t now, web_response *r) {
    bool post = !strcmp(method, "POST");
    if (!strcmp(method, "GET") && (!strcmp(uri, "/") || !strcmp(uri, "/index.html"))) {
        r->code = 200, r->type = "text/html; charset=utf-8", r->body = web_page, r->len = web_page_len;
        return 0;
    }
    if (!strcmp(method, "GET") && !strcmp(uri, "/b612.ttf")) {
        r->code = 200, r->type = "font/ttf", r->body = (const char *)b612_bold_ttf, r->len = b612_bold_ttf_len;
        return 0;
    }
    if (strncmp(uri, "/api/", 5)) return json(r, 404, "{\"error\":\"Not found.\"}");
    if (!csrf) return json(r, 403, "{\"error\":\"The header X-DoorMoji is missing.\"}");
    const char *api = uri + 5;
    if (post && !strcmp(api, "login")) return login(body, len, now, r);
    if (!session_ok(cookie, now)) return json(r, 401, "{\"error\":\"Log in with the PIN.\"}");

    if (!post && !strcmp(api, "status")) return status(r);
    if (!post) return json(r, 404, "{\"error\":\"Not found.\"}");
    if (!strcmp(api, "logout")) {
        token[0] = 0;
        snprintf(r->cookie, sizeof r->cookie, "dm=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0");
        return json(r, 200, "{\"ok\":true}");
    }
    if (!strncmp(api, "send?type=", 10)) {
        char *end;
        long type = strtol(api + 10, &end, 10);
        if (*end || (type != DM_TEXT && type != DM_IMAGE && type != DM_BRIGHTNESS && type != DM_PIN))
            return json(r, 400, "{\"error\":\"Unknown type.\"}");
        if (len > DM_MAX_PAYLOAD) return json(r, 200, "{\"status\":%d}", DM_ERR_SIZE);
        return json(r, 200, "{\"status\":%d}", plat->apply((uint8_t)type, body, (uint32_t)len));
    }
    if (!strcmp(api, "frame")) {
        r->code = 200, r->type = "application/octet-stream", r->body = r->buf;
        r->len = dm_result_frame((uint8_t *)r->buf, (uint8_t)frame(body, len));
        return 0;
    }
    if (!strcmp(api, "preset")) {  // a quick status: its index, 0 to 5
        if (len != 1 || body[0] < '0' || body[0] >= '0' + DM_PRESETS) return json(r, 400, "{\"error\":\"Use 0 to 5.\"}");
        uint8_t type;
        uint32_t n;
        uint8_t *p = dm_preset_load((unsigned)(body[0] - '0'), &type, &n);
        if (!p) return json(r, 200, "{\"status\":%d}", DM_ERR_MEMORY);
        int st = plat->apply(type, p, n);
        free(p);
        return json(r, 200, "{\"status\":%d}", st);
    }
    if (!strcmp(api, "sleep")) {
        if (len != 1 || body[0] < '0' || body[0] > '4') return json(r, 400, "{\"error\":\"Use 0 to 4.\"}");
        plat->set_sleep((uint8_t)(body[0] - '0'));
        return json(r, 200, "{\"ok\":true}");
    }
    if (!strcmp(api, "forget")) {
        plat->forget_phones();
        return json(r, 200, "{\"ok\":true}");
    }
    if (!strcmp(api, "allow")) {
        plat->allow_pairing();
        return json(r, 200, "{\"ok\":true}");
    }
    return json(r, 404, "{\"error\":\"Not found.\"}");
}

void web_handle(const char *method, const char *uri, const char *cookie, bool csrf, const uint8_t *body, size_t len,
                uint32_t now, web_response *r) {
    r->cookie[0] = 0;
    handle(method, uri, cookie, csrf, body, len, now, r);
}
