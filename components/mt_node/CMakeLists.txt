# Meshtastic node engine: portable C11 (no ESP-IDF headers in the sources); host-tested in tests/host/node.cmake.
idf_component_register(SRCS "src/mt_node.c" INCLUDE_DIRS "include" REQUIRES mt_core meshtastic_protos)
