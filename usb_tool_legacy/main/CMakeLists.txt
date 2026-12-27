idf_component_register(SRCS "main.c" "music_mode.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_lcd esp_driver_spi esp_driver_gpio esp_driver_i2c esp_driver_sdmmc sdmmc fatfs vfs tinyusb esp_tinyusb app_update esp_partition esp_timer esp_wifi esp_netif esp_event nvs_flash esp_http_client json)
