idf_component_register(
    SRCS "main.cpp"
    INCLUDE_DIRS "../.." ""
    REQUIRES cogitor-iot cogitor-app cogitor-esp32 cogitor-fs cogitor_netbridge nvs_flash)
