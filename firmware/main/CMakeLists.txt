idf_component_register(SRCS "main.c" "wb_core.c" "wb_locale.c" "wb_render.c" "wb_weather.c" "wb_weather_parse.c" "wb_ota.c" "wb_blow.c" "wb_charge.c" "wb_power.c"
                    "wb_input.c" "wb_joystick.c" "wb_transport.c" "wb_ble_link.c" "wb_led.c" "wb_audio.c" "wb_amp.c" "wb_music.c" "wb_voice_wire.c" "wb_nochat.c" "wb_codec.c" "wb_aquarium.c" "wb_lcd_io.c" "wb_diag.c" "wb_ui.c" "wb_wifi.c" "wb_touch.c" "esp_hid_gap.c"
                    INCLUDE_DIRS ".")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-Wl,--wrap=_esp_error_check_failed")
target_add_binary_data(${COMPONENT_LIB} "${PROJECT_DIR}/assets/ota-public.pem" TEXT)
target_add_binary_data(${COMPONENT_LIB} "${PROJECT_DIR}/assets/branding/boot-logo.rgb565" BINARY)
