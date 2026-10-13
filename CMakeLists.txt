cmake_minimum_required(VERSION 3.10)
project(ReconProject)

if(MSVC)
    add_compile_options(/utf-8)
endif()

add_subdirectory(drivers/DLP3010Ctrl)
add_subdirectory(drivers/DLP4500Ctrl)
add_subdirectory(drivers/CAMERACtrl)
add_subdirectory(drivers/PLATFORMCtrl)
add_subdirectory(drivers/DHPositionPlatformCtrl)

add_subdirectory(applications/depth_phrase_calibration)
add_subdirectory(applications/static_scan)
add_subdirectory(applications/rotary_scan)
