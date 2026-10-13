cmake_minimum_required(VERSION 3.16)
project(DLP4500Ctrl VERSION 1.0.0 LANGUAGES C CXX)

option(DLP4500_USE_BUNDLED_HIDAPI "Build HIDAPI from the SDK sources" ON)
option(DLP4500_BUILD_LEGACY_SDK "Build the original OpenCV-based SDK classes too" OFF)
option(DLP4500_BUILD_SAMPLE "Build the interactive DLP4500 control sample" ON)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(DLP4500_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/include)
set(DLP4500_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/src)
set(DLP4500_3P_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../third_party)
set(DLP4500_HIDAPI_DIR ${DLP4500_3P_DIR}/hidapi-master)

set(DLP4500_SOURCES
    ${DLP4500_SRC_DIR}/dlp_sdk.cpp
    ${DLP4500_SRC_DIR}/dlp_platforms/lightcrafter_4500/dlpc350_api.cpp
    ${DLP4500_SRC_DIR}/dlp_platforms/lightcrafter_4500/dlpc350_usb.cpp
)

if(DLP4500_BUILD_LEGACY_SDK)
    list(APPEND DLP4500_SOURCES
        ${DLP4500_SRC_DIR}/common/debug.cpp
        ${DLP4500_SRC_DIR}/common/module.cpp
        ${DLP4500_SRC_DIR}/common/other.cpp
        ${DLP4500_SRC_DIR}/common/parameters.cpp
        ${DLP4500_SRC_DIR}/common/returncode.cpp
        ${DLP4500_SRC_DIR}/common/image/image.cpp
        ${DLP4500_SRC_DIR}/common/image/image_window.cpp
        ${DLP4500_SRC_DIR}/common/pattern/pattern.cpp
        ${DLP4500_SRC_DIR}/common/pattern/pattern_sequence.cpp
        ${DLP4500_SRC_DIR}/dlp_platforms/dlp_platform.cpp
        ${DLP4500_SRC_DIR}/dlp_platforms/lightcrafter_4500/common.cpp
        ${DLP4500_SRC_DIR}/dlp_platforms/lightcrafter_4500/dlpc350_firmware.cpp
        ${DLP4500_SRC_DIR}/dlp_platforms/lightcrafter_4500/lcr4500.cpp
    )
endif()

if(DLP4500_USE_BUNDLED_HIDAPI)
    if(WIN32)
        list(APPEND DLP4500_SOURCES ${DLP4500_HIDAPI_DIR}/windows/hid.c)
    elseif(UNIX AND NOT APPLE)
        list(APPEND DLP4500_SOURCES ${DLP4500_HIDAPI_DIR}/libusb/hid.c)
    else()
        message(FATAL_ERROR "Bundled HIDAPI supports Windows/Linux here; use external HIDAPI otherwise")
    endif()
endif()

add_library(dlp4500_core STATIC ${DLP4500_SOURCES})
add_library(DLP4500::Core ALIAS dlp4500_core)

target_include_directories(dlp4500_core PUBLIC
    ${DLP4500_INCLUDE_DIR}
)

find_package(Threads REQUIRED)
target_link_libraries(dlp4500_core PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(dlp4500_core PRIVATE /utf-8)
endif()

if(DLP4500_BUILD_LEGACY_SDK)
    find_package(OpenCV REQUIRED COMPONENTS core imgproc imgcodecs highgui)
    target_include_directories(dlp4500_core PUBLIC ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(dlp4500_core PUBLIC ${OpenCV_LIBS})
else()
    target_compile_definitions(dlp4500_core PUBLIC DLP4500_CONTROL_ONLY=1)
endif()

if(DLP4500_USE_BUNDLED_HIDAPI)
    target_include_directories(dlp4500_core PRIVATE ${DLP4500_HIDAPI_DIR}/hidapi)
else()
    find_path(DLP4500_HIDAPI_INCLUDE_DIR hidapi.h PATH_SUFFIXES hidapi)
    find_library(DLP4500_HIDAPI_LIBRARY NAMES hidapi hidapi-hidraw hidapi-libusb)
    if(NOT DLP4500_HIDAPI_INCLUDE_DIR OR NOT DLP4500_HIDAPI_LIBRARY)
        message(FATAL_ERROR "External HIDAPI not found; set DLP4500_HIDAPI_INCLUDE_DIR and DLP4500_HIDAPI_LIBRARY")
    endif()
    target_include_directories(dlp4500_core PRIVATE ${DLP4500_HIDAPI_INCLUDE_DIR})
    target_link_libraries(dlp4500_core PRIVATE ${DLP4500_HIDAPI_LIBRARY})
endif()

if(WIN32)
    target_link_libraries(dlp4500_core PRIVATE
        setupapi
        user32
        gdi32
    )
elseif(UNIX AND NOT APPLE AND DLP4500_USE_BUNDLED_HIDAPI)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(USB REQUIRED libusb-1.0)

    target_include_directories(dlp4500_core PRIVATE ${USB_INCLUDE_DIRS})
    target_link_libraries(dlp4500_core PRIVATE ${USB_LIBRARIES})
endif()

if(DLP4500_BUILD_SAMPLE)
    add_executable(runDLP4500 Sample/runDLP4500.cpp)
    target_link_libraries(runDLP4500 PRIVATE DLP4500::Core)
    if(MSVC)
        target_compile_options(runDLP4500 PRIVATE /utf-8)
    endif()
endif()

install(TARGETS dlp4500_core
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

install(DIRECTORY include/
    DESTINATION include/DLP4500Ctrl
)

message(STATUS "DLP4500Ctrl: bundled HIDAPI = ${DLP4500_USE_BUNDLED_HIDAPI}")
message(STATUS "DLP4500Ctrl: legacy SDK = ${DLP4500_BUILD_LEGACY_SDK}")
message(STATUS "DLP4500Ctrl: sample = ${DLP4500_BUILD_SAMPLE}")
