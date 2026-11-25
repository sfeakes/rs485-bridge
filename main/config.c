#include "config.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "config";
static br_cfg_t  g_cfg;
static net_cfg_t g_net;

static esp_err_t save_blob(const char *key, const void *p, size_t n)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open("bridge", NVS_READWRITE, &h);
    if (e != ESP_OK) return e;
    e = nvs_set_blob(h, key, p, n);
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    return e;
}

static bool load_blob(const char *key, void *p, size_t n)
{
    nvs_handle_t h;
    if (nvs_open("bridge", NVS_READONLY, &h) != ESP_OK) return false;
    size_t len = n;
    esp_err_t e = nvs_get_blob(h, key, p, &len);
    nvs_close(h);
    return e == ESP_OK && len == n;
}

void config_load(void)
{
    br_cfg_defaults(&g_cfg);
    br_cfg_t tmp;
    if (load_blob("cfg", &tmp, sizeof tmp) && !br_cfg_validate(&tmp)) g_cfg = tmp;
    else ESP_LOGW(TAG, "no valid saved bridge config, using defaults (sniff-only)");

    memset(&g_net, 0, sizeof g_net);
    strcpy(g_net.hostname, "poolbridge");
    net_cfg_t n;
    if (load_blob("net", &n, sizeof n)) {
        n.ssid[sizeof n.ssid - 1] = 0; n.pass[sizeof n.pass - 1] = 0;
        n.hostname[sizeof n.hostname - 1] = 0; n.web_pass[sizeof n.web_pass - 1] = 0;
        g_net = n;
        if (!g_net.hostname[0]) strcpy(g_net.hostname, "poolbridge");
    }
}

void config_get(br_cfg_t *out) { *out = g_cfg; }

esp_err_t config_set(const br_cfg_t *in)
{
    g_cfg = *in;
    return save_blob("cfg", &g_cfg, sizeof g_cfg);
}

net_cfg_t *config_net(void) { return &g_net; }
esp_err_t config_net_save(void) { return save_blob("net", &g_net, sizeof g_net); }
