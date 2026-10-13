#=====================================================================
# RuntimeDeps.cmake
#
# 应用（static_scan / rotary_scan / depth_phrase_calibration）在链接
# dlp_core / camera_core 静态库后，运行时还需要其背后的动态库：
#   - CAMERACtrl/bin   : Pylon 相机运行库 + opencv_world455.dll
#   - DLP3010Ctrl/bin  : cyusbserial.dll
# 这些文件原本只随各驱动模块的 Sample exe（runBasler/runDLP3010）
# 通过 POST_BUILD 复制，静态库本身不携带复制行为。本文件提供两个
# 函数，供各应用把自己所需的运行时文件复制到自身 exe 输出目录。
#
# 用法（在 add_executable 之后、文件末尾）：
#   include(${PROJECT_ROOT}/cmake/RuntimeDeps.cmake)
#   copy_camera_runtime_deps(<target>)
#   copy_dlp_runtime_deps(<target>)
#
# 说明：本文件为构建辅助文件，请勿删除。仓库根目录在 include 处理时
# 缓存到 _RUNTIME_DEPS_REPO_ROOT；切勿在函数内重新用 CMAKE_CURRENT_LIST_DIR
# 推算路径——在函数体内它指向"调用处"的 CMakeLists 目录而非本文件目录。
#=====================================================================

# 顶层（被 include 时）缓存仓库根：本文件位于 <仓库根>/cmake/ 下
get_filename_component(_RUNTIME_DEPS_REPO_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. ABSOLUTE)

#---------------------------------------------------------------------
# 复制相机运行时文件（Pylon / OpenCV）到目标 exe 目录
#---------------------------------------------------------------------
function(copy_camera_runtime_deps TARGET_NAME)
    if(NOT WIN32)
        return()
    endif()

    set(_camera_bin ${_RUNTIME_DEPS_REPO_ROOT}/drivers/CAMERACtrl/bin)

    if(NOT EXISTS ${_camera_bin})
        message(WARNING "copy_camera_runtime_deps: 找不到 ${_camera_bin}，跳过相机运行时复制")
        return()
    endif()

    # 与 CAMERACtrl Sample/runBasler 的 POST_BUILD 复制清单保持一致
    set(_runtime_files
        PylonBase_v10.dll
        PylonUtility_v10.dll
        PylonGUI_v10.dll
        PylonC_v10.dll
        GCBase_MD_VC141_v3_1_Basler_pylon_v3.dll
        GenApi_MD_VC141_v3_1_Basler_pylon_v3.dll
        log4cpp_MD_VC141_v3_1_Basler_pylon_v3.dll
        PylonUsb_v10_TL.dll
        ProducerU3V.cti
        MathParser_MD_VC141_v3_1_Basler_pylon_v3.dll
        NodeMapData_MD_VC141_v3_1_Basler_pylon_v3.dll
        XmlParser_MD_VC141_v3_1_Basler_pylon_v3.dll
        Log_MD_VC141_v3_1_Basler_pylon_v3.dll
        opencv_world455.dll
    )

    foreach(_f IN LISTS _runtime_files)
        set(_src ${_camera_bin}/${_f})
        if(EXISTS ${_src})
            add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_src}
                    $<TARGET_FILE_DIR:${TARGET_NAME}>
                COMMENT "Copying ${_f} to output directory"
            )
        endif()
    endforeach()
endfunction()

#---------------------------------------------------------------------
# 复制 DLP 运行时文件（cyusbserial.dll）到目标 exe 目录
#---------------------------------------------------------------------
function(copy_dlp_runtime_deps TARGET_NAME)
    if(NOT WIN32)
        return()
    endif()

    set(_dlp_bin ${_RUNTIME_DEPS_REPO_ROOT}/drivers/DLP3010Ctrl/bin)

    if(NOT EXISTS ${_dlp_bin})
        message(WARNING "copy_dlp_runtime_deps: 找不到 ${_dlp_bin}，跳过 DLP 运行时复制")
        return()
    endif()

    if(EXISTS ${_dlp_bin}/cyusbserial.dll)
        add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_dlp_bin}/cyusbserial.dll
                $<TARGET_FILE_DIR:${TARGET_NAME}>
            COMMENT "Copying cyusbserial.dll to output directory"
        )
    endif()
endfunction()
