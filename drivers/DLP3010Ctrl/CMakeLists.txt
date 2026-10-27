cmake_minimum_required(VERSION 3.10)

project(DLP3010Ctrl VERSION 1.0.0 LANGUAGES C CXX)

#=============================================================================
# Options
#=============================================================================
option(BUILD_SAMPLE "Build the sample application" ON)

#=============================================================================
# C/C++ Standard
#=============================================================================
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

#=============================================================================
# Platform Detection
#=============================================================================
if(WIN32)
    set(PLATFORM_NAME "Windows")
elseif(UNIX AND NOT APPLE)
    set(PLATFORM_NAME "Linux")
else()
    message(WARNING "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

message(STATUS "Platform: ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")

#=============================================================================
# Compiler Flags
#=============================================================================
if(MSVC)
    add_compile_options(/W4 /O2 /utf-8)
elseif(MINGW)
    add_compile_options(-Wall -Wextra -O2 -g)
elseif(UNIX)
    add_compile_options(-Wall -Wextra -O2 -g -fPIC)
endif()

#=============================================================================
# DLP Core Library
#=============================================================================
set(DLP_SOURCES
    src/cypress_i2c.c
    src/dlpc_common.c
    src/dlpc34xx.c
    src/dlp_control.cpp
)
if(WIN32)
    list(APPEND DLP_SOURCES src/cypress_timer_win.c)
endif()

add_library(dlp_core STATIC ${DLP_SOURCES})

target_include_directories(dlp_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

#=============================================================================
# Platform-Specific Link Libraries
#=============================================================================
if(WIN32)
    set(DLP_LIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)
    set(DLP_BIN_DIR ${CMAKE_CURRENT_SOURCE_DIR}/bin)

    if(MSVC)
        target_link_libraries(dlp_core ${DLP_LIB_DIR}/cyusbserial.lib)
    else()
        target_link_libraries(dlp_core ${DLP_BIN_DIR}/cyusbserial.dll)
    endif()

    target_link_libraries(dlp_core winmm)
elseif(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LIBUSB libusb-1.0 REQUIRED)
    set(CYUSB_SERIAL_LIBRARY "" CACHE FILEPATH "Cypress USB-Serial library for Linux builds")
    if(NOT CYUSB_SERIAL_LIBRARY)
        find_library(CYUSB_SERIAL_LIBRARY NAMES cyusbserial)
    endif()
    if(NOT CYUSB_SERIAL_LIBRARY)
        message(FATAL_ERROR "Cypress libcyusbserial was not found. Set CYUSB_SERIAL_LIBRARY to its ARM64 shared library.")
    endif()
    target_include_directories(dlp_core PRIVATE ${LIBUSB_INCLUDE_DIRS})
    target_link_libraries(dlp_core ${LIBUSB_LIBRARIES} ${CYUSB_SERIAL_LIBRARY} pthread rt)
endif()

#=============================================================================
# Sample Application
#=============================================================================
if(BUILD_SAMPLE)
    add_executable(runDLP3010 Sample/runDLP3010.cpp)
    target_link_libraries(runDLP3010 dlp_core)

    if(WIN32 AND EXISTS ${DLP_BIN_DIR}/cyusbserial.dll)
        add_custom_command(
            TARGET runDLP3010 POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                ${DLP_BIN_DIR}/cyusbserial.dll
                $<TARGET_FILE_DIR:runDLP3010>
            COMMENT "Copying cyusbserial.dll to output directory"
        )
    endif()
endif()

#=============================================================================
# Install
#=============================================================================
install(TARGETS dlp_core
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    PUBLIC_HEADER DESTINATION include
)

install(DIRECTORY include/
    DESTINATION include/DLP3010Ctrl
    FILES_MATCHING PATTERN "*.h"
)

#=============================================================================
# Print Summary
#=============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "DLP3010Ctrl Configuration Summary")
message(STATUS "========================================")
message(STATUS "  Platform       : ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Build sample   : ${BUILD_SAMPLE}")
message(STATUS "  Install prefix : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "========================================")
message(STATUS "")
