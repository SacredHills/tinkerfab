find_package(GTest REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Test)
include(GoogleTest)

add_executable(core_tests core_tests.cpp)
target_link_libraries(core_tests PRIVATE tfcore GTest::gtest GTest::gtest_main)
gtest_discover_tests(core_tests DISCOVERY_TIMEOUT 60 DISCOVERY_MODE PRE_TEST)

add_executable(ui_tests ui_tests.cpp)
target_link_libraries(ui_tests PRIVATE tfapp GTest::gtest Qt6::Test)
add_dependencies(ui_tests tinkerfab-mcp)
target_compile_definitions(ui_tests PRIVATE
  TINKERFAB_MCP_HELPER="$<TARGET_FILE:tinkerfab-mcp>")
# UI tests need a display with OpenGL 3.3. On a headless Linux machine run
# ctest through xvfb-run (see TESTING.md).
gtest_discover_tests(ui_tests DISCOVERY_TIMEOUT 60 DISCOVERY_MODE PRE_TEST)
