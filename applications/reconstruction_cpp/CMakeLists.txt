cmake_minimum_required(VERSION 3.20)
project(reconstruction_cpp LANGUAGES C CXX)

if(POLICY CMP0144)
    cmake_policy(SET CMP0144 NEW)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# This directory is intentionally a standalone CMake project. The repository
# top-level CMakeLists.txt currently references an unrelated missing folder.
find_package(OpenCV 4 REQUIRED COMPONENTS core imgcodecs imgproc flann)
find_package(Eigen3 3.3 REQUIRED CONFIG)
find_package(Threads REQUIRED)

# Prefer a normal HDF5 package for Linux/Jetson. The explicit hints support the
# local Windows Anaconda HDF5 development files without modifying machine-wide
# package configuration.
find_package(HDF5 QUIET COMPONENTS C)
if(HDF5_FOUND)
    set(RECONSTRUCTION_HDF5_INCLUDE_DIRS ${HDF5_INCLUDE_DIRS})
    set(RECONSTRUCTION_HDF5_LIBRARIES ${HDF5_LIBRARIES})
else()
    find_path(RECONSTRUCTION_HDF5_INCLUDE_DIR hdf5.h
        HINTS
            "$ENV{CONDA_PREFIX}/Library/include"
            "$ENV{HDF5_ROOT}/include")
    find_library(RECONSTRUCTION_HDF5_LIBRARY NAMES hdf5
        HINTS
            "$ENV{CONDA_PREFIX}/Library/lib"
            "$ENV{HDF5_ROOT}/lib")
    if(NOT RECONSTRUCTION_HDF5_INCLUDE_DIR OR NOT RECONSTRUCTION_HDF5_LIBRARY)
        message(FATAL_ERROR
            "HDF5 C headers/library were not found. Install HDF5 development files or set HDF5_ROOT.")
    endif()
    set(RECONSTRUCTION_HDF5_INCLUDE_DIRS ${RECONSTRUCTION_HDF5_INCLUDE_DIR})
    set(RECONSTRUCTION_HDF5_LIBRARIES ${RECONSTRUCTION_HDF5_LIBRARY})
endif()

# PCL is used by the full point-cloud/ICP stages when available. It is optional
# for the first build milestone so image decoding and calibration can be built
# and validated on machines that do not yet have PCL installed.
option(RECONSTRUCTION_REQUIRE_PCL "Fail configuration if PCL is unavailable" OFF)
if(RECONSTRUCTION_REQUIRE_PCL)
    find_package(PCL REQUIRED COMPONENTS common filters kdtree search)
else()
    find_package(PCL QUIET COMPONENTS common filters kdtree search)
endif()
if(PCL_FOUND)
    message(STATUS "PCL found: ${PCL_VERSION}")
else()
    message(WARNING "PCL was not found; this build can run phase A only.")
endif()

include(CTest)
set(RECONSTRUCTION_RUNTIME_DIRS "" CACHE STRING
    "Runtime DLL directories for Windows tests/launcher, separated by semicolons")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/runtime_directories.txt" "${RECONSTRUCTION_RUNTIME_DIRS}")
if(BUILD_TESTING)
    add_test(NAME online_pipeline COMMAND ICP_reconstruction --pipeline-self-test
        --output ${CMAKE_CURRENT_SOURCE_DIR}/reports/pipeline_tests)
    set_tests_properties(online_pipeline PROPERTIES TIMEOUT 30)
    if(WIN32 AND RECONSTRUCTION_RUNTIME_DIRS)
        string(REPLACE ";" "\\;" pipeline_test_path "${RECONSTRUCTION_RUNTIME_DIRS};$ENV{PATH}")
        set_tests_properties(online_pipeline PROPERTIES ENVIRONMENT "PATH=${pipeline_test_path}")
    endif()
endif()
if(BUILD_TESTING AND PCL_FOUND)
    add_test(NAME axis_constrained_registration COMMAND ICP_reconstruction --registration-self-test)
    add_test(NAME scan_recovery COMMAND ICP_reconstruction --scan-self-test
        --output ${CMAKE_CURRENT_SOURCE_DIR}/reports/recovery_tests)
    if(WIN32 AND RECONSTRUCTION_RUNTIME_DIRS)
        if(CMAKE_VERSION VERSION_GREATER_EQUAL "3.22")
            foreach(runtime_dir IN LISTS RECONSTRUCTION_RUNTIME_DIRS)
                set_property(TEST axis_constrained_registration scan_recovery APPEND PROPERTY
                    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${runtime_dir}")
            endforeach()
        else()
            string(REPLACE ";" "\\;" test_path "${RECONSTRUCTION_RUNTIME_DIRS};$ENV{PATH}")
            set_tests_properties(axis_constrained_registration scan_recovery PROPERTIES ENVIRONMENT "PATH=${test_path}")
        endif()
    endif()
endif()

add_executable(ICP_reconstruction ICP_reconstruction.cpp)
target_sources(ICP_reconstruction PRIVATE t16_reconstruction.cpp t16_reconstruction.h)
if(WIN32)
    target_link_libraries(ICP_reconstruction PRIVATE bcrypt)
else()
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    target_link_libraries(ICP_reconstruction PRIVATE OpenSSL::Crypto)
    set_source_files_properties(t16_reconstruction.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
endif()
option(RECONSTRUCTION_ENABLE_CUDA "Build optional CUDA phase decoding (CPU fallback remains available)" OFF)
option(RECONSTRUCTION_CUDA_TESTS "Run differential phase tests on a CUDA device" OFF)
if(RECONSTRUCTION_ENABLE_CUDA)
    enable_language(CUDA)
    find_package(CUDAToolkit REQUIRED)
    target_sources(ICP_reconstruction PRIVATE cuda_phase.cu t16_cuda.cu)
    target_link_libraries(ICP_reconstruction PRIVATE CUDA::cudart)
    target_compile_definitions(ICP_reconstruction PRIVATE RECONSTRUCTION_HAS_CUDA=1)
    set_target_properties(ICP_reconstruction PROPERTIES CUDA_STANDARD 17 CUDA_STANDARD_REQUIRED ON)
    # Preserve threshold/rounding behavior; do not enable fast math or contraction.
    target_compile_options(ICP_reconstruction PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:--fmad=false>)
    if(BUILD_TESTING AND RECONSTRUCTION_CUDA_TESTS)
        add_test(NAME cuda_phase_equivalence COMMAND ICP_reconstruction --phase-backend-self-test
            --output ${CMAKE_CURRENT_BINARY_DIR}/phase_backend_tests)
    endif()
else()
    target_compile_definitions(ICP_reconstruction PRIVATE RECONSTRUCTION_HAS_CUDA=0)
endif()
set_property(SOURCE ICP_reconstruction.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../capture_completion.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/pipeline_queue.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/pipeline_tests.h")
target_include_directories(ICP_reconstruction PRIVATE
    ${OpenCV_INCLUDE_DIRS}
    ${RECONSTRUCTION_HDF5_INCLUDE_DIRS})
target_link_libraries(ICP_reconstruction PRIVATE
    ${OpenCV_LIBS}
    Eigen3::Eigen
    Threads::Threads
    ${RECONSTRUCTION_HDF5_LIBRARIES})

if(PCL_FOUND)
    target_sources(ICP_reconstruction PRIVATE icp_registration.cpp scan_registration.cpp multiview_consistency.cpp pose_graph.cpp)
    # Keep all translation units ABI-compatible even when a localized MSVC
    # /showIncludes prefix prevents Ninja from discovering header dependencies.
    # In particular, ScanGroup layout changes must rebuild the visibility code.
    set_property(SOURCE ICP_reconstruction.cpp icp_registration.cpp
        scan_registration.cpp multiview_consistency.cpp pose_graph.cpp APPEND PROPERTY OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/icp_registration.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/scan_registration.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/multiview_consistency.h")
    # Prefer PCL's dependency headers over unrelated Boost/FLANN headers that
    # can be present in the HDF5 (e.g. Conda) include directory.
    target_include_directories(ICP_reconstruction SYSTEM BEFORE PRIVATE ${PCL_INCLUDE_DIRS})
    target_link_directories(ICP_reconstruction PRIVATE ${PCL_LIBRARY_DIRS})
    target_link_libraries(ICP_reconstruction PRIVATE ${PCL_LIBRARIES})
    target_compile_definitions(ICP_reconstruction PRIVATE RECONSTRUCTION_HAS_PCL=1)
    target_compile_options(ICP_reconstruction PRIVATE ${PCL_DEFINITIONS})
else()
    target_compile_definitions(ICP_reconstruction PRIVATE RECONSTRUCTION_HAS_PCL=0)
endif()

if(MSVC)
    target_compile_options(ICP_reconstruction PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/EHsc>)
else()
    target_compile_options(ICP_reconstruction PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>)
endif()
