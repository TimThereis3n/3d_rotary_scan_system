cmake_minimum_required(VERSION 3.10)

project(PLATFORMCtrl VERSION 1.0.0 LANGUAGES CXX)

option(BUILD_SAMPLE "Build the sample application" ON)

set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(WIN32)
    set(PLATFORM_NAME "Windows")
elseif(UNIX AND NOT APPLE)
    set(PLATFORM_NAME "Linux")
else()
    message(WARNING "Unsupported platform: ${CMAKE_SYSTEM_NAME}")
endif()

message(STATUS "Platform: ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")

if(MSVC)
    add_compile_options(/W4 /O2)
elseif(MINGW)
    add_compile_options(-Wall -Wextra -O2 -g)
elseif(UNIX)
    add_compile_options(-Wall -Wextra -O2 -g -fPIC)
endif()

add_library(platform_core STATIC
    src/platform.cpp
)

target_include_directories(platform_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(WIN32)
    target_link_libraries(platform_core)
elseif(UNIX)
    target_link_libraries(platform_core pthread)
endif()

include(CTest)
if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(serial_port_path_test tests/serial_port_path_test.cpp)
    target_link_libraries(serial_port_path_test platform_core)
    set_property(TARGET serial_port_path_test APPEND_STRING PROPERTY LINK_FLAGS " -Wl,--wrap=open")
    add_test(NAME serial_port_path_test COMMAND serial_port_path_test)
    set_tests_properties(serial_port_path_test PROPERTIES TIMEOUT 15)
endif()

#=============================================================================
# Sample Applications
#=============================================================================
if(BUILD_SAMPLE)
    # 交互式控制台（原有功能）
    add_executable(runPlatform Sample/runPlatform.cpp)
    target_link_libraries(runPlatform platform_core)

    # 360°速度与180°摆臂命令测试程序
    add_executable(test_angles Sample/test_angles.cpp)
    target_link_libraries(test_angles platform_core)

    # Timed continuous-rotation example
    add_executable(rotate_once Sample/rotate_once.cpp)
    target_link_libraries(rotate_once platform_core)

    if(WIN32)
        set_target_properties(runPlatform test_angles rotate_once PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        )
    endif()
endif()

install(TARGETS platform_core
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    PUBLIC_HEADER DESTINATION include
)

install(DIRECTORY include/
    DESTINATION include/PLATFORMCtrl
    FILES_MATCHING PATTERN "*.h"
)

message(STATUS "")
message(STATUS "========================================")
message(STATUS "PLATFORMCtrl Configuration Summary")
message(STATUS "========================================")
message(STATUS "  Platform       : ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Build sample   : ${BUILD_SAMPLE}")
message(STATUS "  Install prefix : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "========================================")
message(STATUS "")
