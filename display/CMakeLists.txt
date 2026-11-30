# SPDX-License-Identifier: MIT

# The nice!view status screen from ZMK's nice_view shield, with the battery
# percentage added and a Caps Lock marker in place of the WPM graph.
zephyr_library()
zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
zephyr_library_sources(custom_status_screen.c)
zephyr_library_sources(widgets/bolt.c)
zephyr_library_sources(widgets/util.c)

if(NOT CONFIG_ZMK_SPLIT OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  zephyr_library_sources(widgets/status.c)
else()
  zephyr_library_sources(widgets/art.c)
  zephyr_library_sources(widgets/peripheral_status.c)
endif()
