find_package(GTest REQUIRED)
include(GoogleTest)

add_executable(core_tests core_tests.cpp)
target_link_libraries(core_tests PRIVATE tfcore GTest::gtest GTest::gtest_main)
gtest_discover_tests(core_tests DISCOVERY_MODE PRE_TEST)

add_executable(ui_tests ui_tests.cpp)
target_link_libraries(ui_tests PRIVATE tfapp GTest::gtest)
# UI tests need a display with OpenGL 3.3. On a headless Linux machine run
# ctest through xvfb-run (see TESTING.md).
gtest_discover_tests(ui_tests DISCOVERY_MODE PRE_TEST)
