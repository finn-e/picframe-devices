idf_component_register(SRCS "api_client.c"
                            "config_store.c"
                            "wifi_manager.c"
                            "unzip.c"
                            "miniz.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES esp_http_client
                                     esp_wifi
                                     esp_event
                                     esp_netif
                                     esp_http_server
                                     json
                                     lwip
                                     nvs_flash
                                     fatfs
                                     spiffs
                                     driver)
