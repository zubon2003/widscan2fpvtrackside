# IDF v6.0 で cJSON は本体から外れ、idf_component.yml の espressif/cjson を使う
set(extra_requires "")
if(IDF_VERSION_MAJOR LESS 6)
    list(APPEND extra_requires json)
endif()
idf_component_register(
    SRCS "main.cpp" "eth_init.c" "sd_store.c" "ws_node.cpp" "recorder.cpp" "role.c"
         "server.cpp" "sio.cpp" "race.cpp" "saved_race.cpp" "web_api.cpp" "json_util.cpp" "split_sync.cpp"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "calibration.js"   # RotorHazard の calibration.py の JS 版 (/calibration.js)
    REQUIRES esp_eth esp_netif esp_event esp_http_server esp_driver_uart
             esp_driver_gpio esp_driver_sdmmc sdmmc fatfs vfs
             esp_timer nvs_flash esp_hw_support ${extra_requires})
