// The six quick statuses of the touch menu and of the web page (PROTOCOL.md, PRESET). Each one is the built-in text
// of DM_QUICK_STATUSES, or a TEXT, IMAGE or EFFECT with a label from the app. They stay in the last DM_PRESET_AREA
// bytes of the store of the sequence (the partition "sequence"; a file in the simulator): one slot each, with a
// header in the first 4 KB. Platform-neutral.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "seq.h"

#define DM_PRESETS 6
#define DM_PRESET_LABEL_MAX 24
#define DM_PRESET_SLOT 0x2A000u                           // 168 KB
#define DM_PRESET_DATA 4096u                              // the content starts after the header sector
#define DM_PRESET_MAX (DM_PRESET_SLOT - DM_PRESET_DATA)   // content bytes of one quick status
#define DM_PRESET_AREA ((uint32_t)DM_PRESETS * DM_PRESET_SLOT)

// The slots start at base in the store. Reads the labels.
void dm_preset_init(const dm_seq_store *store, uint32_t base);
// A PRESET payload from the app: keeps one quick status, or sets it back to the built-in one. Returns a DM_ status.
// After DM_OK, call dm_preset_refresh where the labels are used (with the LVGL lock).
int dm_preset_set(const uint8_t *p, uint32_t len);
void dm_preset_refresh(void);
// The label of quick status i (the built-in text if the app did not set one), and the colour of its mark.
const char *dm_preset_label(unsigned i);
uint32_t dm_preset_color(unsigned i);
// Quick status i as a message: its type and a malloc'd payload (free it). NULL: no memory or a bad index.
uint8_t *dm_preset_load(unsigned i, uint8_t *type, uint32_t *len);
