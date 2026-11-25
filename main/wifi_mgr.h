#pragma once
#include <stdbool.h>
#include "config.h"
void wifi_mgr_start(const net_cfg_t *n);
typedef struct { bool sta_connected; bool ap_active; char ip[16]; int rssi; char ap_ssid[33]; } wifi_info_t;
void wifi_mgr_info(wifi_info_t *out);
