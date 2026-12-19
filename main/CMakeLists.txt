idf_component_register(
    SRCS
        "main.c"
        "matter_bridge.cpp"
        "ir_storage.c"
        "ir_transmit.c"
        "ir_receive.c"
        "http_server.c"
        "regza_codes.c"
    INCLUDE_DIRS "."
    REQUIRES
        esp_matter
        esp_matter_bridge
        esp_http_server
        nvs_flash
        esp_netif
        driver
        esp_timer
        esp_event
        mdns
        log
        json
)

target_compile_options(${COMPONENT_LIB} PRIVATE "-DCHIP_HAVE_CONFIG_H")
