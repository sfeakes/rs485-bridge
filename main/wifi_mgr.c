/* WiFi: join the configured network; if that fails (or none is set) bring up a fallback
 * access point "RS485Bridge-XXXXXX" (password "rs485bridge") so the bridge can always be configured. */
#include "wifi_mgr.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "mdns.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "wifi";
#define AP_PASS      "rs485bridge"
#define STA_RETRIES_BEFORE_AP  4

static esp_netif_t *sta_if, *ap_if;
static bool have_sta_cfg, got_ip, ap_on;
static int  retries;
static char ip_str[16], ap_ssid[33];

static void start_ap(void)
{
    if (ap_on) return;
    wifi_config_t ap = { 0 };
    strlcpy((char *)ap.ap.ssid, ap_ssid, sizeof ap.ap.ssid);
    ap.ap.ssid_len = strlen(ap_ssid);
    strlcpy((char *)ap.ap.password, AP_PASS, sizeof ap.ap.password);
    ap.ap.max_connection = 3;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    esp_wifi_set_mode(have_sta_cfg ? WIFI_MODE_APSTA : WIFI_MODE_AP);
    esp_wifi_set_config(WIFI_IF_AP, &ap);
    ap_on = true;
    ESP_LOGW(TAG, "fallback AP '%s' up (http://192.168.4.1)", ap_ssid);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        got_ip = false;
        if (++retries >= STA_RETRIES_BEFORE_AP) start_ap();
        esp_wifi_connect();
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        snprintf(ip_str, sizeof ip_str, IPSTR, IP2STR(&e->ip_info.ip));
        got_ip = true; retries = 0;
        ESP_LOGI(TAG, "connected, ip %s", ip_str);
        if (ap_on) { esp_wifi_set_mode(WIFI_MODE_STA); ap_on = false; }
    }
}

void wifi_mgr_start(const net_cfg_t *n)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    sta_if = esp_netif_create_default_wifi_sta();
    ap_if  = esp_netif_create_default_wifi_ap();
    (void)ap_if;

    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(ap_ssid, sizeof ap_ssid, "RS485Bridge-%02X%02X%02X", mac[3], mac[4], mac[5]);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_netif_set_hostname(sta_if, n->hostname);

    have_sta_cfg = n->ssid[0] != 0;
    if (have_sta_cfg) {
        wifi_config_t sta = { 0 };
        strlcpy((char *)sta.sta.ssid, n->ssid, sizeof sta.sta.ssid);
        strlcpy((char *)sta.sta.password, n->pass, sizeof sta.sta.password);
        sta.sta.threshold.authmode = n->pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
        ESP_ERROR_CHECK(esp_wifi_start());
    } else {
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
        ESP_ERROR_CHECK(esp_wifi_start());
        start_ap();
    }

    if (mdns_init() == ESP_OK) {
        mdns_hostname_set(n->hostname);
        mdns_instance_name_set("RS485 bridge");
        mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    }
}

void wifi_mgr_info(wifi_info_t *o)
{
    memset(o, 0, sizeof *o);
    o->sta_connected = got_ip;
    o->ap_active = ap_on;
    strlcpy(o->ip, got_ip ? ip_str : (ap_on ? "192.168.4.1" : ""), sizeof o->ip);
    strlcpy(o->ap_ssid, ap_on ? ap_ssid : "", sizeof o->ap_ssid);
    wifi_ap_record_t r;
    if (got_ip && esp_wifi_sta_get_ap_info(&r) == ESP_OK) o->rssi = r.rssi;
}
