# The local node's identity key (main/local/identity_key.c).
mt_add_test(test_identity_key CORE sha256.c TEST test_identity_key.c)
target_sources(test_identity_key PRIVATE ${MT_ROOT}/main/local/identity_key.c)
target_include_directories(test_identity_key PRIVATE ${MT_ROOT}/main/local ${MT_CORE}/include)
