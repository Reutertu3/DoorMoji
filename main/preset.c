#include "preset.h"

#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "effect.h"
#include "proto.h"

#define MAGIC 0x31504D44  // "DMP1"

typedef struct {
    uint32_t magic, len, crc;
    uint8_t type, label_len;
    char label[DM_PRESET_LABEL_MAX];
} header;

static const struct {
    const char *text;
    uint32_t color;
} builtin[DM_PRESETS] = {
#define X(text, color) {text, color},
    DM_QUICK_STATUSES
#undef X
};

static const dm_seq_store *st;
static uint32_t base;
static char labels[DM_PRESETS][DM_PRESET_LABEL_MAX + 1];

static uint32_t slot(unsigned i) { return base + i * DM_PRESET_SLOT; }

// A TEXT, IMAGE or EFFECT payload that the display can show.
static int check_content(uint8_t type, const uint8_t *p, uint32_t n) {
    if (type == DM_EFFECT) {
        dm_effect e;
        int r = dm_effect_parse(p, n, &e);
        if (r != DM_OK) return r;
        type = e.type, p = e.payload, n = e.len;
    }
    if (type == DM_TEXT) {
        dm_text t;
        return dm_text_parse(p, n, &t);
    }
    return type == DM_IMAGE ? dm_image_check(p, n) : DM_ERR_FORMAT;
}

// The header of slot i, if the slot has a quick status from the app. Flash data is not trusted.
static bool read_header(unsigned i, header *h) {
    return st && st->read(slot(i), h, sizeof *h) && h->magic == MAGIC && h->len <= DM_PRESET_MAX &&
           (h->type == DM_TEXT || h->type == DM_IMAGE || h->type == DM_EFFECT) && h->label_len >= 1 &&
           h->label_len <= DM_PRESET_LABEL_MAX && dm_utf8_ok((const uint8_t *)h->label, h->label_len);
}

void dm_preset_refresh(void) {
    for (unsigned i = 0; i < DM_PRESETS; i++) {
        header h;
        if (read_header(i, &h)) memcpy(labels[i], h.label, h.label_len), labels[i][h.label_len] = 0;
        else strcpy(labels[i], builtin[i].text);
    }
}

void dm_preset_init(const dm_seq_store *store, uint32_t b) {
    st = store, base = b;
    dm_preset_refresh();
}

int dm_preset_set(const uint8_t *p, uint32_t len) {
    if (!st || len < 3 || p[0] >= DM_PRESETS || p[1] > DM_PRESET_LABEL_MAX || len < 3u + p[1]) return DM_ERR_FORMAT;
    unsigned i = p[0];
    uint8_t label_len = p[1], type = p[2 + label_len];
    const uint8_t *content = p + 3 + label_len;
    uint32_t n = len - 3 - label_len;
    if (type == 0) {  // back to the built-in quick status
        if (label_len || n) return DM_ERR_FORMAT;
        return st->erase(slot(i), DM_PRESET_DATA) ? DM_OK : DM_ERR_MEMORY;
    }
    if (!label_len || !dm_utf8_ok(p + 2, label_len)) return DM_ERR_FORMAT;
    if (n > DM_PRESET_MAX) return DM_ERR_SIZE;
    int r = check_content(type, content, n);
    if (r != DM_OK) return r;
    header h;
    memset(&h, 0, sizeof h);
    h.magic = MAGIC, h.len = n, h.crc = dm_crc32(0, content, n), h.type = type, h.label_len = label_len;
    memcpy(h.label, p + 2, label_len);
    // The header goes last: a power loss during the write leaves the built-in quick status, not a broken one.
    uint32_t erase = (DM_PRESET_DATA + n + 4095) & ~4095u;
    if (!st->erase(slot(i), erase) || (n && !st->write(slot(i) + DM_PRESET_DATA, content, n)) ||
        !st->write(slot(i), &h, sizeof h))
        return DM_ERR_MEMORY;
    return DM_OK;
}

const char *dm_preset_label(unsigned i) { return i < DM_PRESETS ? labels[i] : ""; }

uint32_t dm_preset_color(unsigned i) { return i < DM_PRESETS ? builtin[i].color : 0; }

uint8_t *dm_preset_load(unsigned i, uint8_t *type, uint32_t *len) {
    if (i >= DM_PRESETS) return NULL;
    header h;
    if (read_header(i, &h)) {
        uint8_t *p = malloc(h.len ? h.len : 1);
        if (p && st->read(slot(i) + DM_PRESET_DATA, p, h.len) && dm_crc32(0, p, h.len) == h.crc &&
            check_content(h.type, p, h.len) == DM_OK) {
            *type = h.type, *len = h.len;
            return p;
        }
        free(p);
    }
    // The built-in quick status: its text in its colour.
    uint32_t c = builtin[i].color, bg = DM_QUICK_STATUS_BG;
    dm_text t = {.fg = {(uint8_t)(c >> 16), (uint8_t)(c >> 8), (uint8_t)c},
                 .bg = {(uint8_t)(bg >> 16), (uint8_t)(bg >> 8), (uint8_t)bg},
                 .size = DM_QUICK_STATUS_SIZE, .text = builtin[i].text, .text_len = (uint32_t)strlen(builtin[i].text)};
    uint8_t *p = malloc(128);
    uint32_t n = p ? dm_text_build(&t, p, 128) : 0;
    if (!n) return free(p), NULL;
    *type = DM_TEXT, *len = n;
    return p;
}
