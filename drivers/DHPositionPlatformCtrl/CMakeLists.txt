cmake_minimum_required(VERSION 3.10)

project(DHPositionPlatformCtrl VERSION 1.0.0 LANGUAGES CXX)

#=============================================================================
# Options
#=============================================================================
option(BUILD_SAMPLE "Build the sample application" ON)

#=============================================================================
# C/C++ Standard
#=============================================================================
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
    add_compile_options(/W4 /O2)
elseif(MINGW)
    add_compile_options(-Wall -Wextra -O2 -g)
elseif(UNIX)
    add_compile_options(-Wall -Wextra -O2 -g -fPIC)
endif()

#=============================================================================
# DH Position Platform Core Library
#=============================================================================
add_library(dh_platform_core STATIC
    src/platform.cpp
)

target_include_directories(dh_platform_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Windows: CreateFileA/WriteFile/CloseHandle 等来自 kernel32，MSVC 默认自动链接；
# 显式链接保证 MinGW 等工具链下也能正确链接串口相关系统库。
if(WIN32)
    target_link_libraries(dh_platform_core kernel32)
elseif(UNIX)
    # 若后续移植到 Linux，可在 src 中加入 termios 实现并链接 pthread
    target_link_libraries(dh_platform_core pthread)
endif()

#=============================================================================
# Sample Application (if present)
#=============================================================================
if(BUILD_SAMPLE AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/Sample)
    add_executable(runDHPositionPlatform
        Sample/runDHPositionPlatform.cpp
    )
    target_link_libraries(runDHPositionPlatform dh_platform_core)

    if(WIN32)
        set_target_properties(runDHPositionPlatform PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        )
    endif()
endif()

#=============================================================================
# Install
#=============================================================================
install(TARGETS dh_platform_core
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    PUBLIC_HEADER DESTINATION include
)

install(DIRECTORY include/
    DESTINATION include/DHPositionPlatformCtrl
    FILES_MATCHING PATTERN "*.h"
)

#=============================================================================
# Print Summary
#=============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "DHPositionPlatformCtrl Configuration Summary")
message(STATUS "========================================")
message(STATUS "  Platform       : ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Build sample   : ${BUILD_SAMPLE}")
message(STATUS "  Install prefix : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "========================================")
message(STATUS "")
