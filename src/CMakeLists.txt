idf_component_register(
    SRCS "main.cpp" "../lib/rg_core/rg_core.cpp"
    INCLUDE_DIRS "." "../lib/rg_core"
    REQUIRES
        esp_driver_gpio
        esp_driver_rmt
        esp_driver_usb_serial_jtag
        esp_event
        esp_http_server
        esp_netif
        esp_timer
        esp_wifi
        lwip
        nvs_flash
        bt
)
