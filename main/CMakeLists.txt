idf_component_register(
    SRCS "main.c" "config.c" "bridge_cfg.c" "tracker.c" "bridge_core.c" "bridge_hw.c"
         "logbuf.c" "wifi_mgr.c" "webui.c"
    INCLUDE_DIRS "."
    EMBED_FILES "web/index.html"
    REQUIRES esp_driver_uart esp_timer nvs_flash esp_wifi esp_netif esp_event
             esp_http_server app_update esp_system)
