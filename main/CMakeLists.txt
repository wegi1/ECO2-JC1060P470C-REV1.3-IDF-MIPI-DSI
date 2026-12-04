idf_component_register(
    SRCS 
        "main.cpp"
        "RTC.cpp"
        "renderer.cpp"
        "rx8025t.c"
        "wifi_ntp.cpp"
        "wifi_portal.cpp"
    INCLUDE_DIRS 
        "."
        "fonts"
    EMBED_FILES "c6_fw.zip"
    REQUIRES 
        lcd 
        touch 
        driver 
        esp_timer 
        esp_mm 
        esp_hw_support 
        esp_wifi 
        esp_netif 
        esp_event
        nvs_flash 
        lwip
        spiffs
        esp_new_jpeg
        esp_http_server
        esp_http_client
        app_update
        esp_rom
)
add_custom_target(force_app_desc_rebuild ALL
    COMMAND ${CMAKE_COMMAND} -E touch "${IDF_PATH}/components/esp_app_format/esp_app_desc.c"
)
add_dependencies(__idf_esp_app_format force_app_desc_rebuild)
spiffs_create_partition_image(storage "${CMAKE_CURRENT_LIST_DIR}/../FOTOS" FLASH_IN_PROJECT)
