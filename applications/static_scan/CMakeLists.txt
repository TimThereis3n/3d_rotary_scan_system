cmake_minimum_required(VERSION 3.10)
project(static_scan)

# 工程内源码含 UTF-8 中文，MSVC 默认按本地代码页(936/GBK)解析会破坏字符串字面量
# （报 C2001/C2143/C2065 等）并产生 C4819 警告；独立构建时同样需要 /utf-8。
if(MSVC)
    add_compile_options(/utf-8)
endif()

add_executable(static_scan main.cpp)
target_compile_features(static_scan PRIVATE cxx_std_17)

# 图像保存路径：与 CAMERACtrl 保持一致，指向 applications/image_saved
get_filename_component(PROJECT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
if(WIN32)
    target_compile_definitions(static_scan PRIVATE
        IMAGE_SAVED_PATH="${PROJECT_ROOT}/applications/image_saved")
else()
    target_compile_definitions(static_scan PRIVATE
        IMAGE_SAVED_PATH="applications/image_saved")
endif()

# 显式声明所依赖驱动的头文件位置（dlp_core/camera_core 通过 PUBLIC 传递，
# 此处显式列出可保证 IDE/静态分析及独立构建时能找到 camera.h、dlp_control.h 等）
target_include_directories(static_scan PRIVATE
    ${PROJECT_ROOT}/drivers/DLP3010Ctrl/include
    ${PROJECT_ROOT}/drivers/CAMERACtrl/include
)
if(WIN32)
    target_include_directories(static_scan PRIVATE
        ${PROJECT_ROOT}/drivers/CAMERACtrl/include/opencv_include
        ${PROJECT_ROOT}/drivers/CAMERACtrl/include/pylon_include
    )
endif()

# 依赖的驱动库目标由各驱动 CMakeLists 定义。根 CMakeLists 整仓构建时这些目标已存在，
# 直接复用；独立构建本工程时则自动引入对应驱动子目录，否则链接期会报 LNK1181 找不到 lib。
if(NOT TARGET dlp_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Disable driver samples when building as dependency" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/DLP3010Ctrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/DLP3010Ctrl)
endif()
if(NOT TARGET camera_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Disable driver samples when building as dependency" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/CAMERACtrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/CAMERACtrl)
endif()

target_link_libraries(static_scan dlp_core camera_core)

# 复制依赖驱动的运行时 DLL（Pylon/OpenCV/cyusbserial）到 exe 输出目录
include(${PROJECT_ROOT}/cmake/RuntimeDeps.cmake)
copy_camera_runtime_deps(static_scan)
copy_dlp_runtime_deps(static_scan)
