idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "../.." ""
    REQUIRES cogitor-iot cogitor-app cogitor-esp32 cogitor-fs cogitor-extensions cogitor_netbridge esp_timer esp_app_format nvs_flash)
