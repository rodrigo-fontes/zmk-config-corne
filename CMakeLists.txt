if(CONFIG_ZMK_DISPLAY AND CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
  target_sources(app PRIVATE src/custom_status_screen.c src/flipkin_logo.c)
endif()

if(CONFIG_ZMK_DISPLAY AND CONFIG_ZMK_EXT_POWER AND CONFIG_SETTINGS)
  target_sources(app PRIVATE src/oled_power.c)
endif()

if(CONFIG_ZMK_SPLIT_PERIPHERAL_HID_INDICATORS AND CONFIG_ZMK_SPLIT_ROLE_CENTRAL AND CONFIG_ZMK_SPLIT_BLE)
  target_sources(app PRIVATE src/caps_resync.c)
endif()
