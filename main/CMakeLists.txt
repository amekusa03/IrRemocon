idf_component_register(
    SRCS
        "main.c"
        "ir_transmit.c"
        "http_server.c"
        "regza_codes.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_wifi
        esp_http_server
        nvs_flash
        esp_netif
        driver
        esp_timer
        esp_event
        log
        json
)
