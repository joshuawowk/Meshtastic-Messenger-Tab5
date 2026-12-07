# test_mesh_proto: main/mesh/mesh_proto.cpp (the app's FromRadio decoder, plain C++ over nanopb) with no ESP-IDF in it.
# Fragments load in alphabetical order, so the nanopb sources are globbed again here rather than taken from node.cmake.
enable_language(CXX)
set(CMAKE_CXX_STANDARD 17)
file(GLOB MT_MP_PB_SRCS ${MT_ROOT}/components/meshtastic_protos/nanopb/*.c
     ${MT_ROOT}/components/meshtastic_protos/proto/meshtastic/*.pb.c)
set_source_files_properties(${MT_MP_PB_SRCS} PROPERTIES COMPILE_OPTIONS "-w")
mt_add_test(test_mesh_proto TEST test_mesh_proto.c)
target_sources(test_mesh_proto PRIVATE ${MT_ROOT}/main/mesh/mesh_proto.cpp ${MT_MP_PB_SRCS})
target_include_directories(test_mesh_proto PRIVATE ${MT_ROOT}/main/mesh
    ${MT_ROOT}/components/meshtastic_protos/nanopb ${MT_ROOT}/components/meshtastic_protos/proto)
