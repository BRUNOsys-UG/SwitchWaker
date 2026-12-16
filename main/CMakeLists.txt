idf_component_register(SRCS "main.cpp"
    INCLUDE_DIRS "."
    REQUIRES arduino-esp32 bt esp_hid esp_event esp_hw_support nvs_flash espressif__mqtt)
