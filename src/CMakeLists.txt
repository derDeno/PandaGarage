idf_component_register(
    SRCS "app_main.cpp" "network.cpp" "http.cpp" "mqtt.cpp" "peripherals.cpp" "storage.cpp"
         "release.cpp"
    INCLUDE_DIRS "../lib/PandaHCP/src" "../src"
    REQUIRES esp_driver_gpio esp_driver_uart esp_event esp_http_server esp_netif
             esp_system esp_timer esp_wifi nvs_flash mbedtls mqtt mdns littlefs efuse
             esp_driver_i2c esp_driver_ledc app_update esp_app_format esp_http_client
)
target_link_libraries(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../prebuilt/libPandaHCP.a")
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_BINARY_DIR}")
