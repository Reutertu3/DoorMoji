#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

// Starts the GATT server "DoorMoji". Each complete message goes to cb (from the Bluetooth task).
void ble_start(dm_on_message cb);
void ble_send_result(uint8_t code);
// The name in the advertising and in the GAP service (DM_NAME_MAX bytes at most). Call it before ble_start too.
void ble_set_name(const char *name);
bool ble_connected(void);
int ble_bonds(void);           // paired phones
int ble_pairing_left_s(void);
void ble_allow_pairing(void);  // a new phone can pair for DM_PAIRING_WINDOW_S seconds
void ble_forget_all(void);     // removes all paired phones and disconnects the phone  // seconds in which a new phone can pair; -1: no phone is paired, pairing is open
