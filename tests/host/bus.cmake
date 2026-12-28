# The DMA bus before a reset and at a start (main/board/sentinel_bus.h).
mt_add_test(test_sentinel_bus TEST test_sentinel_bus.c)
target_include_directories(test_sentinel_bus PRIVATE ${MT_ROOT}/main/board)
