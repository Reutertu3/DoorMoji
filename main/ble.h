#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "proto.h"

// Starts the GATT server "DoorMoji". Each complete message goes to cb (from the Bluetooth task).
void ble_start(dm_on_message cb);
void ble_send_result(uint8_t code);
bool ble_connected(void);
int ble_bonds(void);           // paired phones
int ble_pairing_left_s(void);  // seconds in which a new phone can pair; -1: no phone is paired, pairing is open
