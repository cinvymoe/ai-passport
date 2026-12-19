idf_component_register(
    SRCS "main.c"
         "demo_navigation.c"
         "ui_pixel.c"
         "ui_pixel_math.c"
         "demo_radio.c"
         "mahjong_score.c"
         "mahjong_proto.c"
         "mahjong_store.c"
         "mahjong_transfer.c"
         "mahjong_webconf.c"
         "dns_server.c"
         "demo_mahjong.c"
         "app_power.c"
         "app_power_idle.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_event esp_hw_support esp_netif esp_timer esp_wifi nvs_flash
    PRIV_REQUIRES esp_http_server lwip
)

target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/app_font_20.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/app_font_40.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/app_font_cjk_20.c"
)
