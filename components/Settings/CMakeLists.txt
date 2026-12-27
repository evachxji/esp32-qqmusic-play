idf_component_register(SRCS "Settings.cpp" "service/settings_service.cpp" "assets/img_app_settings.c"
    INCLUDE_DIRS "." "service" REQUIRES app_support esp_wifi
    PRIV_REQUIRES esp_app_format esp_system esp_hw_support spi_flash esp_psram)
