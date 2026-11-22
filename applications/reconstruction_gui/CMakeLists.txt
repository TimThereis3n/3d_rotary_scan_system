cmake_minimum_required(VERSION 3.20)
project(reconstruction_gui LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets SerialPort Core5Compat OpenGL OpenGLWidgets Concurrent Network)
# Honor an explicit PCL_DIR first, then search configured package prefixes and
# common installation layouts (including vcpkg triplet installations).
set(GUI_PCL_ROOT "" CACHE PATH "PCL installation prefix used by the reconstruction GUI")
set(_GUI_PCL_HINTS)
if(GUI_PCL_ROOT)
    list(APPEND _GUI_PCL_HINTS "${GUI_PCL_ROOT}")
endif()
if(PCL_ROOT)
    list(APPEND _GUI_PCL_HINTS "${PCL_ROOT}")
endif()
if(DEFINED ENV{PCL_ROOT})
    list(APPEND _GUI_PCL_HINTS "$ENV{PCL_ROOT}")
endif()
if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    list(APPEND _GUI_PCL_HINTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
endif()
if(DEFINED ENV{VCPKG_ROOT} AND VCPKG_TARGET_TRIPLET)
    list(APPEND _GUI_PCL_HINTS "$ENV{VCPKG_ROOT}/installed/${VCPKG_TARGET_TRIPLET}")
endif()
if(CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # PCL's cross-target config imports VTK host tools that cannot run in WSL.
    # The PCL I/O shared library carries its VTK runtime dependencies itself.
    find_package(PCL CONFIG REQUIRED COMPONENTS common
        HINTS ${_GUI_PCL_HINTS}
        PATH_SUFFIXES share/pcl lib/cmake/pcl lib/cmake/PCL cmake)
    foreach(_component io filters features search kdtree surface)
        find_library(GUI_PCL_${_component}_LIBRARY NAMES pcl_${_component} HINTS ${PCL_LIBRARY_DIRS} REQUIRED)
        list(APPEND PCL_LIBRARIES ${GUI_PCL_${_component}_LIBRARY})
    endforeach()
    find_library(GUI_OPENNI_LIBRARY NAMES OpenNI
        PATHS "${CMAKE_SYSROOT}/usr/lib" NO_DEFAULT_PATH)
    if(GUI_OPENNI_LIBRARY)
        list(APPEND PCL_LIBRARIES ${GUI_OPENNI_LIBRARY})
    endif()
else()
    find_package(PCL CONFIG REQUIRED COMPONENTS common io filters features search kdtree surface
        HINTS ${_GUI_PCL_HINTS}
        PATH_SUFFIXES share/pcl lib/cmake/pcl lib/cmake/PCL cmake)
endif()
set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

# Share preview dependencies with the tests that reuse the GUI sources.
add_library(gui_point_cloud_dependencies INTERFACE)
target_include_directories(gui_point_cloud_dependencies SYSTEM INTERFACE ${PCL_INCLUDE_DIRS})
target_link_libraries(gui_point_cloud_dependencies INTERFACE
    Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Concurrent ${PCL_LIBRARIES})

# Resolve Release/Debug DLLs from the PCL installation selected by find_package.
# Static PCL builds do not need this deployment step.
function(copy_gui_pcl_runtime target)
    if(NOT WIN32)
        return()
    endif()
    foreach(_config IN ITEMS RELEASE DEBUG)
        foreach(_component IN ITEMS IO COMMON FILTERS FEATURES SEARCH KDTREE SURFACE)
            set(_library "${PCL_${_component}_LIBRARY}")
            if(_config STREQUAL "DEBUG" AND PCL_${_component}_LIBRARY_DEBUG)
                set(_library "${PCL_${_component}_LIBRARY_DEBUG}")
            endif()
            if(NOT _library)
                message(FATAL_ERROR "PCL ${_component} import library is missing.")
            endif()
            get_filename_component(_lib_dir "${_library}" DIRECTORY)
            get_filename_component(_name "${_library}" NAME_WE)
            unset(_pcl_${_component}_dll_${_config} CACHE)
            find_file(_pcl_${_component}_dll_${_config} NAMES "${_name}.dll"
                HINTS "${_lib_dir}/../bin" "${_lib_dir}" "${PCL_ROOT}/bin"
                    "$ENV{PCL_ROOT}/bin" "${PCL_DIR}/../../bin"
                NO_DEFAULT_PATH)
            if(NOT _pcl_${_component}_dll_${_config})
                if(PCL_SHARED_LIBS)
                    message(FATAL_ERROR "PCL ${_component} runtime DLL not found for ${_config}: ${_name}.dll. Set PCL_DIR/PCL_ROOT to the matching shared PCL installation.")
                endif()
                return()
            endif()
        endforeach()
    endforeach()
    get_filename_component(_compiler_bin "${CMAKE_LINKER}" DIRECTORY)
    foreach(_component IN ITEMS IO COMMON FILTERS FEATURES SEARCH KDTREE SURFACE)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${CMAKE_COMMAND}"
                "-DPCL_LIBRARY=$<IF:$<CONFIG:Debug>,${_pcl_${_component}_dll_DEBUG},${_pcl_${_component}_dll_RELEASE}>"
                "-DOUTPUT_DIRECTORY=$<TARGET_FILE_DIR:${target}>"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_PLATFORM=windows+pe"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_TOOL=dumpbin"
                "-DCMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND=${_compiler_bin}/dumpbin.exe"
                -P "${PROJECT_ROOT}/cmake/DeployGuiPclRuntime.cmake"
            COMMENT "Deploying PCL ${_component} runtime dependencies"
            VERBATIM)
    endforeach()
endfunction()

add_executable(reconstruction_gui
    main.cpp
    main_window.cpp
    main_window.h
    mobile_connection_dialog.cpp mobile_connection_dialog.h
    task_paths.h
    main_window.ui
    hardware_backend.cpp
    hardware_backend.h
    hardware_protocol.cpp
    hardware_protocol.h
    resources.qrc
    led_current_dialog.cpp
    led_current_dialog.h
    led_current_dialog.ui
    point_cloud_preview.cpp
    point_cloud_preview.h
    point_cloud_preview.ui
    point_cloud_viewer.cpp
    point_cloud_viewer.h
    point_cloud_data.cpp
    point_cloud_data.h
    measurement_page.cpp measurement_page.h
    cloud_cleanup.cpp cloud_cleanup.h
    mesh_processing.cpp mesh_processing.h
    mesh_page.cpp mesh_page.h)

target_sources(reconstruction_gui PRIVATE manual_alignment.cpp manual_alignment.h
    manual_alignment_page.cpp manual_alignment_page.h)
if(WIN32)
    # Desktop GUI has no companion console; tests remain console executables.
    set_target_properties(reconstruction_gui PROPERTIES WIN32_EXECUTABLE TRUE)
    enable_language(RC)
    configure_file(app_icon.rc.in "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc" @ONLY)
    target_sources(reconstruction_gui PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc")
    set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/app_icon.rc" APPEND PROPERTY
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/GUI.ico")
endif()

# Reuse the acquisition system's SDK headers/libraries. Do not copy SDKs or
# pull unrelated applications into this standalone build.
get_filename_component(PROJECT_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
if(NOT TARGET dlp_core)
    set(BUILD_SAMPLE OFF CACHE BOOL "Build driver samples" FORCE)
    add_subdirectory(${PROJECT_ROOT}/drivers/DLP3010Ctrl ${CMAKE_CURRENT_BINARY_DIR}/drivers/DLP3010Ctrl)
endif()
set(PYLON_ROOT ${PROJECT_ROOT}/drivers/CAMERACtrl)
set(CAMERACtrl_INCLUDE_DIR ${PROJECT_ROOT}/drivers/CAMERACtrl/include)
if(WIN32)
    set(GUI_PYLON_INCLUDE_DIRS ${PYLON_ROOT}/include/pylon_include)
    set(GUI_PYLON_LIBRARIES
        ${PYLON_ROOT}/lib/PylonBase_v10.lib
        ${PYLON_ROOT}/lib/PylonUtility_v10.lib
        ${PYLON_ROOT}/lib/GCBase_MD_VC141_v3_1_Basler_pylon_v3.lib
        ${PYLON_ROOT}/lib/GenApi_MD_VC141_v3_1_Basler_pylon_v3.lib)
else()
    find_package(pylon REQUIRED)
    set(GUI_PYLON_LIBRARIES pylon::pylon)
endif()
target_include_directories(reconstruction_gui PRIVATE ${CAMERACtrl_INCLUDE_DIR})
target_include_directories(reconstruction_gui SYSTEM PRIVATE ${GUI_PYLON_INCLUDE_DIRS})
target_link_libraries(reconstruction_gui PRIVATE Qt6::Widgets Qt6::SerialPort
    Qt6::Core5Compat Qt6::OpenGL Qt6::OpenGLWidgets Qt6::Concurrent
    gui_point_cloud_dependencies dlp_core ${GUI_PYLON_LIBRARIES})
target_link_libraries(reconstruction_gui PRIVATE Qt6::Network)
add_custom_target(gui_mobile_service_files
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:reconstruction_gui>/mobile_service"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PROJECT_ROOT}/applications/mobile_companion/service/scan_service.py"
        "${PROJECT_ROOT}/applications/mobile_companion/service/geometry.py"
        "${PROJECT_ROOT}/applications/mobile_companion/service/ai_assistant.py"
        "${PROJECT_ROOT}/applications/mobile_companion/service/knowledge_base.py"
        "${PROJECT_ROOT}/applications/mobile_companion/service/requirements-qr.txt"
        "$<TARGET_FILE_DIR:reconstruction_gui>/mobile_service"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${PROJECT_ROOT}/applications/mobile_companion/service/qr_vendor"
        "$<TARGET_FILE_DIR:reconstruction_gui>/mobile_service/qr_vendor")
add_dependencies(reconstruction_gui gui_mobile_service_files)
include(${PROJECT_ROOT}/cmake/RuntimeDeps.cmake)
copy_camera_runtime_deps(reconstruction_gui)
copy_dlp_runtime_deps(reconstruction_gui)
copy_gui_pcl_runtime(reconstruction_gui)
if(WIN32)
    get_target_property(QT_QMAKE_EXECUTABLE Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(QT_BIN_DIR ${QT_QMAKE_EXECUTABLE} DIRECTORY)
    add_custom_command(TARGET reconstruction_gui POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${QT_BIN_DIR}/Qt6SerialPort.dll" "${QT_BIN_DIR}/Qt6Core5Compat.dll"
            $<TARGET_FILE_DIR:reconstruction_gui>)
endif()

if(MSVC)
    target_compile_options(reconstruction_gui PRIVATE /W4 /permissive- /utf-8)
else()
    target_compile_options(reconstruction_gui PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(mesh_reconstruct_cli EXCLUDE_FROM_ALL mesh_reconstruct_cli.cpp
    mesh_processing.cpp mesh_processing.h point_cloud_data.cpp point_cloud_data.h)
target_link_libraries(mesh_reconstruct_cli PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
if(MSVC)
    target_compile_options(mesh_reconstruct_cli PRIVATE /W4 /permissive- /utf-8)
endif()
copy_gui_pcl_runtime(mesh_reconstruct_cli)

include(CTest)
if(BUILD_TESTING)
    add_executable(host_progress_test host_progress_test.cpp host_progress.h)
    target_link_libraries(host_progress_test PRIVATE Qt6::Core)
    if(MSVC)
        target_compile_options(host_progress_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME host_progress_test COMMAND host_progress_test)
    set_tests_properties(host_progress_test PROPERTIES LABELS "cli" TIMEOUT 15)
    add_executable(point_cloud_formats_test point_cloud_formats_test.cpp point_cloud_data.cpp point_cloud_data.h point_cloud_formats.h)
    target_link_libraries(point_cloud_formats_test PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
    if(MSVC)
        target_compile_options(point_cloud_formats_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    copy_gui_pcl_runtime(point_cloud_formats_test)
    add_test(NAME point_cloud_formats_test COMMAND point_cloud_formats_test)
    set_tests_properties(point_cloud_formats_test PROPERTIES LABELS "cli" TIMEOUT 90)
    add_executable(mobile_connection_test mobile_connection_test.cpp
        mobile_connection_dialog.cpp mobile_connection_dialog.h point_cloud_data.cpp point_cloud_data.h)
    target_link_libraries(mobile_connection_test PRIVATE Qt6::Widgets)
    target_link_libraries(mobile_connection_test PRIVATE Qt6::Network Qt6::Concurrent)
    target_link_libraries(mobile_connection_test PRIVATE gui_point_cloud_dependencies)
    copy_gui_pcl_runtime(mobile_connection_test)
    if(MSVC)
        target_compile_options(mobile_connection_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME mobile_connection_test COMMAND mobile_connection_test)
    set_tests_properties(mobile_connection_test PROPERTIES LABELS "gui" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(WIN32)
        set_property(TEST mobile_connection_test APPEND PROPERTY ENVIRONMENT
            "QT_QPA_PLATFORM_PLUGIN_PATH=${QT_BIN_DIR}/../plugins/platforms")
    endif()
    add_executable(cloud_cleanup_test cloud_cleanup_test.cpp cloud_cleanup.cpp cloud_cleanup.h
        point_cloud_data.cpp point_cloud_data.h)
    target_link_libraries(cloud_cleanup_test PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
    if(MSVC)
        target_compile_options(cloud_cleanup_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    copy_gui_pcl_runtime(cloud_cleanup_test)
    add_test(NAME cloud_cleanup_test COMMAND cloud_cleanup_test)
    set_tests_properties(cloud_cleanup_test PROPERTIES TIMEOUT 90 LABELS "cli")

    add_executable(manual_alignment_test manual_alignment_test.cpp
        manual_alignment.cpp manual_alignment.h manual_alignment_page.cpp manual_alignment_page.h
        point_cloud_data.cpp point_cloud_data.h point_cloud_viewer.cpp point_cloud_viewer.h)
    target_link_libraries(manual_alignment_test PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
    if(MSVC)
        target_compile_options(manual_alignment_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    copy_gui_pcl_runtime(manual_alignment_test)
    add_test(NAME manual_alignment_test COMMAND manual_alignment_test)
    set_tests_properties(manual_alignment_test PROPERTIES TIMEOUT 120 LABELS "cli"
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(WIN32)
        set_tests_properties(manual_alignment_test PROPERTIES ENVIRONMENT
            "QT_QPA_PLATFORM=offscreen;QT_QPA_PLATFORM_PLUGIN_PATH=${QT_BIN_DIR}/../plugins/platforms")
        add_test(NAME manual_alignment_render_test COMMAND manual_alignment_test --render)
        set_tests_properties(manual_alignment_render_test PROPERTIES TIMEOUT 120 LABELS "gui")
    endif()
    add_executable(mesh_processing_test mesh_processing_test.cpp
        mesh_processing.cpp mesh_processing.h point_cloud_data.cpp point_cloud_data.h)
    target_link_libraries(mesh_processing_test PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
    if(MSVC)
        target_compile_options(mesh_processing_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    copy_gui_pcl_runtime(mesh_processing_test)
    add_test(NAME mesh_processing_test COMMAND mesh_processing_test)
    set_tests_properties(mesh_processing_test PROPERTIES TIMEOUT 120 LABELS "cli")
    add_executable(point_cloud_preview_test
        point_cloud_preview_test.cpp
        point_cloud_preview.cpp point_cloud_preview.h point_cloud_preview.ui
        point_cloud_viewer.cpp point_cloud_viewer.h
        point_cloud_data.cpp point_cloud_data.h)
    target_link_libraries(point_cloud_preview_test PRIVATE Qt6::Widgets gui_point_cloud_dependencies)
    copy_gui_pcl_runtime(point_cloud_preview_test)
    if(MSVC)
        target_compile_options(point_cloud_preview_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME point_cloud_data_test COMMAND point_cloud_preview_test)
    set_tests_properties(point_cloud_data_test PROPERTIES TIMEOUT 90)
    if(WIN32)
        add_test(NAME point_cloud_render_test COMMAND point_cloud_preview_test --render)
        set_tests_properties(point_cloud_render_test PROPERTIES TIMEOUT 90 LABELS "gui")
    endif()
    add_executable(task_paths_test task_paths_test.cpp)
    target_link_libraries(task_paths_test PRIVATE Qt6::Core)
    if(MSVC)
        target_compile_options(task_paths_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME task_paths_test COMMAND task_paths_test)

    add_executable(camera_parameters_test camera_parameters_test.cpp)
    target_include_directories(camera_parameters_test PRIVATE ${CAMERACtrl_INCLUDE_DIR})
    target_include_directories(camera_parameters_test SYSTEM PRIVATE ${GUI_PYLON_INCLUDE_DIRS})
    target_link_libraries(camera_parameters_test PRIVATE ${GUI_PYLON_LIBRARIES})
    add_test(NAME camera_parameters_test COMMAND camera_parameters_test)

    add_executable(hardware_protocol_test
        hardware_protocol_test.cpp
        hardware_protocol.cpp
        hardware_protocol.h)
    target_link_libraries(hardware_protocol_test PRIVATE Qt6::Core5Compat)
    add_test(NAME hardware_protocol_test COMMAND hardware_protocol_test)

    # Exercise UI state changes without opening a device or issuing SDK commands.
    get_target_property(GUI_TEST_SOURCES reconstruction_gui SOURCES)
    list(REMOVE_ITEM GUI_TEST_SOURCES main.cpp)
    add_executable(hardware_controls_test hardware_controls_test.cpp ${GUI_TEST_SOURCES})
    target_include_directories(hardware_controls_test PRIVATE ${CAMERACtrl_INCLUDE_DIR})
    target_include_directories(hardware_controls_test SYSTEM PRIVATE ${GUI_PYLON_INCLUDE_DIRS})
    target_compile_definitions(hardware_controls_test PRIVATE RECONSTRUCTION_GUI_TESTING)
    target_link_libraries(hardware_controls_test PRIVATE Qt6::Widgets Qt6::SerialPort
        Qt6::Core5Compat gui_point_cloud_dependencies dlp_core ${GUI_PYLON_LIBRARIES})
    target_link_libraries(hardware_controls_test PRIVATE Qt6::Network Qt6::Concurrent)
    if(MSVC)
        target_compile_options(hardware_controls_test PRIVATE /W4 /permissive- /utf-8)
    endif()
    copy_gui_pcl_runtime(hardware_controls_test)
    add_test(NAME hardware_controls_test COMMAND hardware_controls_test)
    set_tests_properties(hardware_controls_test PROPERTIES LABELS "gui" ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(WIN32)
        set_property(TEST hardware_controls_test APPEND PROPERTY ENVIRONMENT
            "QT_QPA_PLATFORM_PLUGIN_PATH=${QT_BIN_DIR}/../plugins/platforms")
    endif()

    add_executable(dlp_read_timing_test
        dlp_read_timing_test.cpp
        ${PROJECT_ROOT}/drivers/DLP3010Ctrl/src/dlp_control.cpp
        ${PROJECT_ROOT}/drivers/DLP3010Ctrl/src/dlpc_common.c
        ${PROJECT_ROOT}/drivers/DLP3010Ctrl/src/dlpc34xx.c)
    target_include_directories(dlp_read_timing_test PRIVATE
        ${PROJECT_ROOT}/drivers/DLP3010Ctrl/include)
    if(MSVC)
        target_compile_options(dlp_read_timing_test PRIVATE /utf-8)
    endif()
    add_test(NAME dlp_read_timing_test COMMAND dlp_read_timing_test)
    # These tests do not create windows, inspect widgets or access devices.
    set_tests_properties(point_cloud_data_test task_paths_test camera_parameters_test
        hardware_protocol_test dlp_read_timing_test PROPERTIES LABELS "cli")

endif()
