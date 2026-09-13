idf_component_register(SRCS "main.c"
                            "axp2101.c"
                            "epd_7in3f.c"
                            "display_overlay.c"
                       INCLUDE_DIRS "."
                       REQUIRES picframes-common
                       PRIV_REQUIRES fatfs spiffs json esp_http_client esp_wifi nvs_flash lwip app_update driver esp_https_ota esp_http_server)
