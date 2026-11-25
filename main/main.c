#include "nvs_flash.h"
#include "esp_log.h"
#include "config.h"
#include "logbuf.h"
#include "bridge_hw.h"
#include "wifi_mgr.h"
#include "webui.h"

void app_main(void)
{
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    config_load();
    logbuf_init();

    br_cfg_t c;
    config_get(&c);
    bridge_hw_start(&c);              /* bus timing first: it must never wait on WiFi */
    wifi_mgr_start(config_net());
    webui_start();
}
