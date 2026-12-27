# The way back to Sentinel (main/board/sentinel_leave.c, included by the test).
mt_add_test(test_sentinel_leave TEST test_sentinel_leave.c)
target_include_directories(test_sentinel_leave PRIVATE ${MT_ROOT}/main/board)
