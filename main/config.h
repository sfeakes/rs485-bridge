#pragma once
#include "esp_err.h"
#include "bridge_cfg.h"

typedef struct {
    char ssid[33];
    char pass[65];
    char hostname[32];
    char web_pass[33];     /* empty = no HTTP authentication (user name is always "admin") */
} net_cfg_t;

void       config_load(void);
void       config_get(br_cfg_t *out);
esp_err_t  config_set(const br_cfg_t *in);       /* store in NVS (caller validates first) */
net_cfg_t *config_net(void);
esp_err_t  config_net_save(void);
