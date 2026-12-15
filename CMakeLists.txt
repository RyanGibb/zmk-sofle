# SPDX-License-Identifier: MIT

if(CONFIG_EYELASH_ROLLER)
  zephyr_library()
  zephyr_library_sources(drivers/sensor/eyelash_roller.c)
endif()

if(CONFIG_EYELASH_BLE_NAME_SYNC)
  target_sources(app PRIVATE src/ble_name.c)
endif()

if(CONFIG_EYELASH_BEHAVIOR_REPLANT)
  target_sources(app PRIVATE src/behaviors/behavior_replant.c)
endif()

if(CONFIG_EYELASH_BEHAVIOR_IDLE)
  target_sources(app PRIVATE src/behaviors/behavior_idle.c)
endif()

if(CONFIG_EYELASH_BEHAVIOR_ROOTS_PACE)
  target_sources(app PRIVATE src/behaviors/behavior_roots_pace.c)
endif()

if(CONFIG_RAW_HID)
  target_sources(app PRIVATE src/layer_hid.c src/version_hid.c)
endif()

if(CONFIG_ZMK_DISPLAY AND CONFIG_EYELASH_STATUS_SCREEN)
  add_subdirectory(display)
endif()
