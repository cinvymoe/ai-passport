idf_component_register(
    SRCS "main.c"
         "voice_app.c"
         "voice_state.c"
         "voice_xiaozhi.c"
         "voice_ui.c"
         "voice_audio.c"
         "voice_audio_resample.c"
         "voice_audio_ring.c"
         "voice_net.c"
         "voice_net_parse.c"
         "voice_provisioning.c"
         "voice_input.c"
         "voice_battery.c"
         "voice_message.c"
         "voice_message_core.c"
         "voice_lvgl_assert.c"
    INCLUDE_DIRS "."
    REQUIRES bsp esp_event esp_hw_support esp_http_client esp_http_server esp_netif esp_timer esp_wifi lwip nvs_flash
)

target_sources(${COMPONENT_LIB} PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/voice_font_14.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/voice_font_16.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/voice_font_20.c"
    "${CMAKE_CURRENT_LIST_DIR}/../assets/fonts/voice_font_28.c"
)

# LVGL static archive references voice_lvgl_assert_fail from C objects. Pull
# that object from libmain.a on the first archive pass so the later LVGL
# archive resolves it without depending on link order.
target_link_options(${COMPONENT_LIB} INTERFACE "LINKER:-u,voice_lvgl_assert_fail")
