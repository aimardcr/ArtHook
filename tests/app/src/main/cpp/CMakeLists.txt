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

target_link_libraries(${CMAKE_PROJECT_NAME}
        arthook::arthook
        android
        log)

# Standalone JNI controls can run without loading the hook bridge.
add_library(artbaseline SHARED art-baseline.cpp)
target_compile_definitions(artbaseline PRIVATE ARTHOOK_TEST_ABI="${ANDROID_ABI}")

# Exercise the same link interface as an external app. A passing run on a
# 4 KiB phone alone would miss a regression in the 64-bit ELF alignment.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
    # Only arthooktest inherits this from arthook::arthook.
    target_link_options(artbaseline PRIVATE
            "-Wl,-z,max-page-size=16384" "-Wl,-z,common-page-size=16384")
    set(alignment_check "${CMAKE_CURRENT_SOURCE_DIR}/check-load-alignment.cmake")
    foreach(test_lib IN ITEMS ${CMAKE_PROJECT_NAME} artbaseline)
        set_property(TARGET ${test_lib} APPEND PROPERTY LINK_DEPENDS "${alignment_check}")
        add_custom_command(TARGET ${test_lib} POST_BUILD
                COMMAND "${CMAKE_COMMAND}" "-DREADELF=${CMAKE_READELF}"
                        "-DLIBRARY=$<TARGET_FILE:${test_lib}>" -P "${alignment_check}"
                VERBATIM)
    endforeach()
endif()
