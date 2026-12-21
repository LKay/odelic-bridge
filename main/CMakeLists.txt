# Sources shared by all firmwares; the flavour-specific ones are added below (see ODELIC_FLAVOR in ../CMakeLists.txt).
set(common_sources app_main.cpp ble_scan.cpp board.cpp config.cpp led.cpp odelic_ble.cpp web_ui.cpp wifi_net.cpp)

if(ODELIC_FLAVOR STREQUAL "matter")
    idf_component_register(SRCS ${common_sources} matter_bridge.cpp pairing.cpp thread_route.cpp
                           PRIV_INCLUDE_DIRS "." "${ESP_MATTER_PATH}/examples/common/utils")
    target_compile_options(${COMPONENT_LIB} PRIVATE "-DCHIP_HAVE_CONFIG_H")
    # thread_route.cpp wraps the stack's IPv6 route hook (see the comment there).
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lwip_hook_ip6_route" "-Wl,-u,__wrap_lwip_hook_ip6_route")
elseif(ODELIC_FLAVOR STREQUAL "zigbee")
    # The Zigbee SDK itself comes from the components/zigbee_sdk component (see ../CMakeLists.txt).
    idf_component_register(SRCS ${common_sources} zigbee_bridge.cpp
                           PRIV_INCLUDE_DIRS ".")
    # Selects the Zigbee variants in app_main.cpp and web_ui.cpp.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ODELIC_ZIGBEE=1)
    # The SDK's EZB_ZHA_COLOR_DIMMABLE_LIGHT_CONFIG() default-configuration macro (a C designated initializer) leaves
    # two members of the colour cluster struct unnamed, which ESP-IDF's C++ flags (-Werror) reject. It is the SDK's
    # macro; the members are zero, as in the SDK's own C examples.
    set_source_files_properties(zigbee_bridge.cpp PROPERTIES COMPILE_OPTIONS -Wno-missing-field-initializers)
else()
    idf_component_register(SRCS ${common_sources} mqtt_bridge.cpp
                           PRIV_INCLUDE_DIRS ".")
    # Selects the MQTT variants in app_main.cpp and web_ui.cpp.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ODELIC_MQTT=1)
endif()
