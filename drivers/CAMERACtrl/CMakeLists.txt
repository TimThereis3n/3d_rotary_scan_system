cmake_minimum_required(VERSION 3.10)

project(CAMERACtrl VERSION 1.0.0 LANGUAGES CXX)

#=============================================================================
# 定义保存路径宏
#=============================================================================
get_filename_component(PROJECT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)

if(WIN32)
    set(IMAGE_SAVED_PATH_VALUE "${PROJECT_ROOT}/applications/image_saved")
else()
    set(IMAGE_SAVED_PATH_VALUE "applications/image_saved")
endif()
add_compile_definitions(IMAGE_SAVED_PATH="${IMAGE_SAVED_PATH_VALUE}")

message(STATUS "Image save path: ${IMAGE_SAVED_PATH_VALUE}")

#=============================================================================
# Options
#=============================================================================
option(BUILD_SAMPLE "Build the sample application" ON)

#=============================================================================
# C++ Standard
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
# OpenCV and Pylon SDK
#=============================================================================
if(WIN32)
    set(OPENCV_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
    set(OPENCV_VERSION 455)
    set(OPENCV_INCLUDE_DIRS ${OPENCV_ROOT}/include/opencv_include)
    set(OPENCV_LIB_DIR ${OPENCV_ROOT}/lib)
    set(OPENCV_BIN_DIR ${OPENCV_ROOT}/bin)

    if(EXISTS ${OPENCV_LIB_DIR}/opencv_world${OPENCV_VERSION}.lib)
        set(OPENCV_LIBRARIES ${OPENCV_LIB_DIR}/opencv_world${OPENCV_VERSION}.lib)
    else()
        message(WARNING "OpenCV library not found")
    endif()

    set(PYLON_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
    set(PYLON_INCLUDE_DIRS ${PYLON_ROOT}/include/pylon_include)
    set(PYLON_LIB_DIR ${PYLON_ROOT}/lib)
    set(PYLON_BIN_DIR ${PYLON_ROOT}/bin)
    set(PYLON_LIBRARIES
        ${PYLON_LIB_DIR}/PylonBase_v10.lib
        ${PYLON_LIB_DIR}/PylonUtility_v10.lib
        ${PYLON_LIB_DIR}/PylonGUI_v10.lib
        ${PYLON_LIB_DIR}/PylonC_v10.lib
        ${PYLON_LIB_DIR}/GCBase_MD_VC141_v3_1_Basler_pylon_v3.lib
        ${PYLON_LIB_DIR}/GenApi_MD_VC141_v3_1_Basler_pylon_v3.lib)
else()
    find_package(OpenCV 4 REQUIRED COMPONENTS core imgcodecs imgproc)
    find_package(pylon CONFIG REQUIRED)
    set(OPENCV_INCLUDE_DIRS ${OpenCV_INCLUDE_DIRS})
    set(OPENCV_LIBRARIES ${OpenCV_LIBS})
    get_target_property(PYLON_INCLUDE_DIRS pylon::Headers INTERFACE_INCLUDE_DIRECTORIES)
    set(PYLON_LIBRARIES pylon::pylon)
endif()

#=============================================================================
# Camera Core Library
#=============================================================================
add_library(camera_core STATIC
    src/camera.cpp
)

target_include_directories(camera_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${PYLON_INCLUDE_DIRS}
    ${OPENCV_INCLUDE_DIRS}
)

target_link_libraries(camera_core
    ${PYLON_LIBRARIES}
    ${OPENCV_LIBRARIES}
)

#=============================================================================
# Sample Application
#=============================================================================
if(BUILD_SAMPLE)
    add_executable(runBasler Sample/runBasler.cpp)
    target_link_libraries(runBasler camera_core)

    if(WIN32)
        # Pylon 核心库
        add_custom_command(
            TARGET runBasler POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/PylonBase_v10.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/PylonUtility_v10.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/PylonGUI_v10.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/PylonC_v10.dll
                $<TARGET_FILE_DIR:runBasler>
            # GenApi 依赖
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/GCBase_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/GenApi_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/log4cpp_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            # Transport Layer（关键）
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/PylonUsb_v10_TL.dll
                $<TARGET_FILE_DIR:runBasler>
            # USB 设备发现
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/ProducerU3V.cti
                $<TARGET_FILE_DIR:runBasler>
            # 其他依赖
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/MathParser_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/NodeMapData_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/XmlParser_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMAND ${CMAKE_COMMAND} -E copy
                ${PYLON_BIN_DIR}/Log_MD_VC141_v3_1_Basler_pylon_v3.dll
                $<TARGET_FILE_DIR:runBasler>
            COMMENT "Copying Pylon DLLs to output directory"
        )

        if(EXISTS ${OPENCV_BIN_DIR}/opencv_world${OPENCV_VERSION}.dll)
            add_custom_command(
                TARGET runBasler POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                    ${OPENCV_BIN_DIR}/opencv_world${OPENCV_VERSION}.dll
                    $<TARGET_FILE_DIR:runBasler>
                COMMENT "Copying OpenCV DLL to output directory"
            )
        endif()
    endif()
endif()

#=============================================================================
# Install
#=============================================================================
install(TARGETS camera_core
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    PUBLIC_HEADER DESTINATION include
)

install(DIRECTORY include/
    DESTINATION include/CAMERACtrl
    FILES_MATCHING PATTERN "*.h"
)

#=============================================================================
# Print Summary
#=============================================================================
message(STATUS "")
message(STATUS "========================================")
message(STATUS "CAMERACtrl Configuration Summary")
message(STATUS "========================================")
message(STATUS "  Platform       : ${PLATFORM_NAME} (${CMAKE_SYSTEM_PROCESSOR})")
message(STATUS "  Image save path: ${PROJECT_ROOT}/applications/image_saved")
message(STATUS "  OpenCV         : ${OPENCV_INCLUDE_DIRS}")
message(STATUS "  Pylon          : ${PYLON_INCLUDE_DIRS}")
message(STATUS "  Build sample   : ${BUILD_SAMPLE}")
message(STATUS "  Install prefix : ${CMAKE_INSTALL_PREFIX}")
message(STATUS "========================================")
message(STATUS "")
