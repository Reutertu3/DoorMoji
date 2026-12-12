// Wi-Fi (station), mDNS and the web server of web.c. The Wi-Fi driver keeps the network in NVS.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "web.h"

void net_start(const web_platform *web);  // connects to the stored network, if there is one
void net_scan(void);
bool net_networks(char *buf, size_t cap);  // the names of the last scan, one per line; false while it runs
void net_connect(const char *ssid, const char *password);
void net_forget(void);                     // forgets the network and switches Wi-Fi off
void net_status(char *buf, size_t cap);    // state, and the address of the web page when connected
bool net_address(char *buf, size_t cap);   // "http://a.b.c.d" when connected
