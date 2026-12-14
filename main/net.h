// Wi-Fi (station), mDNS and the web server of web.c. The display keeps the last 5 networks with a connection and
// their passwords in NVS, and tries them in order.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "web.h"

void net_start(const web_platform *web);  // connects to the stored network, if there is one
void net_scan(void);
void net_set_name(const char *name);  // the mDNS instance name (the name of the display)
bool net_networks(char *buf, size_t cap);  // the names of the last scan, one per line; false while it runs
bool net_saved(const char *ssid);          // the password is saved (and did not fail now)
void net_connect(const char *ssid, const char *password);  // password NULL: the saved password
void net_forget(void);  // forgets the network in use; the next saved network, or Wi-Fi off
void net_status(char *buf, size_t cap);    // state, and the address of the web page when connected
bool net_address(char *buf, size_t cap);   // "http://a.b.c.d" when connected
