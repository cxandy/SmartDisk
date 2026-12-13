idf_component_register(
    SRCS "app_main.c" "settings.c" "diagnostics.c" "storage.c" "traffic.c"
         "display.c" "dashboard.c" "ui_font.c" "buttons.c" "network.c" "web.c" "smb_server.c"
         "usb_net.c" "dns_portal.c" "qrcodegen.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "../web/index.html"
    PRIV_REQUIRES smb2_port lvgl esp_tinyusb tinyusb esp_driver_gpio esp_driver_i2c
                  esp_driver_sdmmc sdmmc fatfs nvs_flash esp_wifi esp_event esp_netif
                  esp_http_server json app_update esp_timer esp_system esp_partition
                  esp_hw_support esp_app_format spi_flash vfs esp_psram bootloader_support
                  lwip)
