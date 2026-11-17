cmake_minimum_required(VERSION 3.10)

project(rotary_scan)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(MSVC)
    add_compile_options(/utf-8)
endif()

add_executable(rotary_scan main.cpp)

# 图像保存目录
get_filename_component(PROJECT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
if(WIN32)
    # Process launcher only; reconstruction algorithms remain portable.
    add_executable(online_scan online_scan.cpp)
    target_compile_definitions(online_scan PRIVATE ONLINE_PROJECT_ROOT="${PROJECT_ROOT}")
else()
    add_executable(online_scan online_scan_linux.cpp)
endif()
if(WIN32)
    target_compile_definitions(rotary_scan PRIVATE
        IMAGE_SAVED_PATH="${PROJECT_ROOT}/applications/image_saved")
else()
    target_compile_definitions(rotary_scan PRIVATE
        IMAGE_SAVED_PATH="applications/image_saved")
endif()

# 依赖的驱动库目标由各驱动 CMakeLists 定义。根 CMakeLists 整仓构建时这些目标已存在，
# 直接复用；独立构建本工程时则自动引入对应驱动子目录
if(NOT TARGET dlp_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Disable driver samples when building as dependency" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/DLP3010Ctrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/DLP3010Ctrl)
endif()
if(NOT TARGET camera_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Disable driver samples when building as dependency" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/CAMERACtrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/CAMERACtrl)
endif()
if(NOT TARGET platform_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Disable driver samples when building as dependency" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/PLATFORMCtrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/PLATFORMCtrl)
endif()

target_link_libraries(rotary_scan dlp_core camera_core platform_core)

# 复制依赖驱动的运行时 DLL（Pylon/OpenCV/cyusbserial）到 exe 输出目录
include(${PROJECT_ROOT}/cmake/RuntimeDeps.cmake)
copy_camera_runtime_deps(rotary_scan)
copy_dlp_runtime_deps(rotary_scan)

include(CTest)
if(BUILD_TESTING)
    add_executable(capture_recovery_test "${PROJECT_ROOT}/applications/capture_recovery_test.cpp")
    target_compile_features(capture_recovery_test PRIVATE cxx_std_17)
    add_test(NAME capture_recovery COMMAND capture_recovery_test)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME capture_pattern_plan COMMAND "${Python3_EXECUTABLE}"
            "${PROJECT_ROOT}/applications/PST16_CyclicGC/cpp/test_multiview_capture.py"
            "$<TARGET_FILE:rotary_scan>")
        add_test(NAME online_skip_replay COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/test_skip_replay.py" "$<TARGET_FILE:online_scan>")
    endif()
endif()
