# SPDX-License-Identifier: MIT

# The nice!view status screen from ZMK's nice_view shield, with a Caps Lock
# marker in place of the WPM graph, and a plant growing on a root-atlas plate
# in place of the balloon and mountain.
zephyr_library()
zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
zephyr_library_sources(custom_status_screen.c)
zephyr_library_sources(widgets/bolt.c)
zephyr_library_sources(widgets/util.c)

if(NOT CONFIG_ZMK_SPLIT OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
  zephyr_library_sources(widgets/status.c)
else()
  zephyr_library_sources(widgets/roots.c)
  zephyr_library_sources(widgets/peripheral_status.c)
  # The plant is drawn afresh at every frame, so its code is built for speed
  # rather than size.
  set_source_files_properties(widgets/roots.c PROPERTIES COMPILE_OPTIONS -O2)
endif()
