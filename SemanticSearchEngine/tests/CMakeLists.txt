# Pinned GoogleTest, built from source (system installs vary too much between machines).
include(FetchContent)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
    URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF)
FetchContent_MakeAvailable(googletest)

include(GoogleTest)

file(GLOB SSE_UNIT_TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/unit/*.cpp)
add_executable(unit_tests ${SSE_UNIT_TEST_SOURCES})
target_link_libraries(unit_tests PRIVATE sse_core GTest::gtest_main)
target_compile_definitions(unit_tests PRIVATE
    SSE_TEST_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
    SSE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_target_properties(unit_tests PROPERTIES BUILD_RPATH "${SSE_RUNTIME_LIB_DIRS}")
gtest_discover_tests(unit_tests DISCOVERY_TIMEOUT 60 DISCOVERY_MODE PRE_TEST PROPERTIES LABELS unit)
