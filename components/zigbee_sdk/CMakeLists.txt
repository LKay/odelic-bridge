# Brings the Zigbee SDK into the build for ODELIC_FLAVOR=zigbee only (see ../../CMakeLists.txt): the component manager
# downloads the dependency in idf_component.yml, so the Matter and MQTT builds never resolve or download it. The
# firmware code that uses the SDK is main/zigbee_bridge.cpp; it is in main so that it links with the BLE client and the
# configuration without a circular dependency between components.
idf_component_register()
