# test_node: components/mt_node on a simulated shared "air". mt_node and the nanopb sources live outside mt_core/src,
# so they are added here with absolute paths (the nanopb/generated files are third-party: warnings off for them only).
file(GLOB MT_PB_SRCS ${MT_ROOT}/components/meshtastic_protos/nanopb/*.c
     ${MT_ROOT}/components/meshtastic_protos/proto/meshtastic/*.pb.c)
set_source_files_properties(${MT_PB_SRCS} PROPERTIES COMPILE_OPTIONS "-w")
mt_add_test(test_node CORE aes.c ctr.c sha256.c x25519.c ccm.c pki.c channel.c region.c header.c dedup.c flood.c
            TEST test_node.c)
target_sources(test_node PRIVATE ${MT_ROOT}/components/mt_node/src/mt_node.c ${MT_PB_SRCS})
target_include_directories(test_node PRIVATE ${MT_ROOT}/components/mt_node/include
    ${MT_ROOT}/components/meshtastic_protos/nanopb ${MT_ROOT}/components/meshtastic_protos/proto)
