# Test app, consumes arthook from five directories up.

cmake_minimum_required(VERSION 3.22.1)
project("arthooktest")

set(ARTHOOK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
get_filename_component(ARTHOOK_ROOT "${ARTHOOK_ROOT}" ABSOLUTE)

add_subdirectory("${ARTHOOK_ROOT}" "${CMAKE_BINARY_DIR}/arthook")

add_library(${CMAKE_PROJECT_NAME} SHARED
        native-lib.cpp
        test_hooks.cpp)

set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES CXX_EXTENSIONS OFF)
target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE ARTHOOK_TEST_ABI="${ANDROID_ABI}")

# APK zip alignment and the ELF load segments are checked independently.
# NDK r27 still defaults to 4 KiB when linking the test app's shared library.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    target_link_options(${CMAKE_PROJECT_NAME} PRIVATE
            "-Wl,-z,max-page-size=16384"
            "-Wl,-z,common-page-size=16384")
endif()

target_link_libraries(${CMAKE_PROJECT_NAME}
        arthook::arthook
        android
        log)
