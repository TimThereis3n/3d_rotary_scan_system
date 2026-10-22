# Copy PCL's DLL dependency closure beside the executable. PCL packages may
# describe IMPORTED_LOCATION as an import library, so TARGET_RUNTIME_DLLS alone
# cannot reliably deploy these packages on Windows.
if(NOT EXISTS "${PCL_LIBRARY}")
    message(FATAL_ERROR "PCL runtime library not found: ${PCL_LIBRARY}")
endif()
get_filename_component(_pcl_bin "${PCL_LIBRARY}" DIRECTORY)
file(GET_RUNTIME_DEPENDENCIES
    LIBRARIES "${PCL_LIBRARY}"
    DIRECTORIES "${_pcl_bin}"
    RESOLVED_DEPENDENCIES_VAR _resolved
    UNRESOLVED_DEPENDENCIES_VAR _unresolved
    PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
    POST_EXCLUDE_REGEXES ".*[Ss][Yy][Ss][Tt][Ee][Mm]32/.*" ".*[Ss][Yy][Ss][Ww][Oo][Ww]64/.*")
if(_unresolved)
    message(FATAL_ERROR "Missing PCL runtime dependencies: ${_unresolved}")
endif()
foreach(_dll IN ITEMS "${PCL_LIBRARY}" ${_resolved})
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${_dll}" "${OUTPUT_DIRECTORY}" RESULT_VARIABLE _copy_result)
    if(NOT _copy_result EQUAL 0)
        message(FATAL_ERROR "Cannot deploy PCL runtime: ${_dll}")
    endif()
endforeach()
