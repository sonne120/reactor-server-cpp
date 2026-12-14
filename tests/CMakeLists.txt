add_executable(rs-tests
    test_crypto.cpp
    test_codec.cpp
    test_timer_queue.cpp
    test_event_loop.cpp
    test_server.cpp)
target_link_libraries(rs-tests PRIVATE rs::rs nlohmann_json::nlohmann_json GTest::gtest_main)
rs_set_warnings(rs-tests)
include(GoogleTest)
gtest_discover_tests(rs-tests DISCOVERY_TIMEOUT 30
    PROPERTIES TIMEOUT 60 ENVIRONMENT "LSAN_OPTIONS=suppressions=${CMAKE_CURRENT_SOURCE_DIR}/lsan.supp")
