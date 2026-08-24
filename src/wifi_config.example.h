//----------------------------------------------------------------
//-- Copy this to wifi_config.h and fill in your own values.
//-- wifi_config.h is gitignored; this example is committed so a fresh
//-- clone knows what the real file has to define.
//----------------------------------------------------------------
#pragma once

#define WIFI_SSID "your-network-name"
#define WIFI_PASS "your-network-password"

// Where the Python server is. This is your PC's LAN address, handed out by
// DHCP - if the router reassigns it, update this and reflash.
#define SERVER_HOST "192.168.1.100"
#define SERVER_PORT 8000
