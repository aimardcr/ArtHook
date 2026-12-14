# SPDX-License-Identifier: Apache-2.0
# Check every PT_LOAD in the test app's final 64-bit shared library.
cmake_minimum_required(VERSION 3.22.1)

execute_process(COMMAND "${READELF}" -lW "${LIBRARY}"
        OUTPUT_VARIABLE headers COMMAND_ERROR_IS_FATAL ANY)
string(REPLACE "\n" ";" lines "${headers}")
set(found FALSE)
foreach(line IN LISTS lines)
    if(line MATCHES "^[ \t]*LOAD[ \t]+")
        if(NOT line MATCHES "[ \t](0x[0-9a-fA-F]+)[ \t\r]*$")
            message(FATAL_ERROR "Cannot read LOAD alignment in ${LIBRARY}: ${line}")
        endif()
        math(EXPR alignment "${CMAKE_MATCH_1}")
        if(alignment LESS 16384)
            message(FATAL_ERROR "${LIBRARY} needs 16 KiB LOAD alignment: ${line}")
        endif()
        set(found TRUE)
    endif()
endforeach()
if(NOT found)
    message(FATAL_ERROR "No LOAD segments found in ${LIBRARY}")
endif()
