cmake_minimum_required(VERSION 3.20)
project(jetson_cypress LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "This wrapper builds the official Linux SDK only.")
endif()
get_filename_component(ARM64_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(CYPRESS_SDK_ROOT "${ARM64_ROOT}/drivers/DLP3010Ctrl/CyUSBSerial_SDK_Linux"
    CACHE PATH "Official Infineon/Cypress Linux SDK source tree")
set(CYPRESS_LIBRARY_SOURCE_DIR "${CYPRESS_SDK_ROOT}/linux/library")
set(CYPRESS_HEADER_DIR "${CYPRESS_SDK_ROOT}/common/header")
if(NOT EXISTS "${CYPRESS_HEADER_DIR}/CyUSBSerial.h")
    message(FATAL_ERROR "Official SDK not found; set CYPRESS_SDK_ROOT.")
endif()
find_path(LIBUSB_INCLUDE_DIR NAMES libusb-1.0/libusb.h REQUIRED)
find_library(LIBUSB_LIBRARY NAMES usb-1.0 REQUIRED)
find_package(Threads REQUIRED)

set(CYPRESS_SOURCES)
foreach(name IN ITEMS cyusb cyuart cyi2c cyspi cyphdc cyjtag cymisc)
    list(APPEND CYPRESS_SOURCES "${CYPRESS_LIBRARY_SOURCE_DIR}/${name}.c")
endforeach()
add_library(cyusbserial SHARED ${CYPRESS_SOURCES})
target_include_directories(cyusbserial PUBLIC "${CYPRESS_HEADER_DIR}"
    PRIVATE "${LIBUSB_INCLUDE_DIR}")
target_link_libraries(cyusbserial PRIVATE "${LIBUSB_LIBRARY}" Threads::Threads)
target_link_options(cyusbserial PRIVATE -Wl,--no-undefined)
set_target_properties(cyusbserial PROPERTIES C_STANDARD 99 C_STANDARD_REQUIRED YES
    VERSION 1.0.0 SOVERSION 1)

add_executable(cypress_smoke "${ARM64_ROOT}/tests/target/cypress_smoke.c")
target_link_libraries(cypress_smoke PRIVATE cyusbserial)
set_target_properties(cypress_smoke PROPERTIES C_STANDARD 11
    C_STANDARD_REQUIRED YES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN/../lib")
install(TARGETS cyusbserial cypress_smoke
    LIBRARY DESTINATION lib RUNTIME DESTINATION bin)
install(FILES "${CYPRESS_HEADER_DIR}/CyUSBSerial.h" DESTINATION include)
install(FILES "${CYPRESS_SDK_ROOT}/license/license.txt"
    DESTINATION share/licenses/cyusbserial)
