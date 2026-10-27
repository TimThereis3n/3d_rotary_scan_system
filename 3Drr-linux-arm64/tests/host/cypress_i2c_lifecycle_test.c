/* Native Linux regression for the actual bridge adapter; no USB access. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "CyUSBSerial.h"
#include "cypress_i2c.h"

enum Failure { NONE, INIT, ENUMERATE, EMPTY, INFO, ACCESS, NO_I2C, OPEN, CONFIG, GPIO };
static enum Failure failure;
static bool initialized, opened, failExit;
static unsigned initCalls, enumCalls, exitCalls, closeCalls;
static int fakeHandle;

CY_RETURN_STATUS CyLibraryInit(void) {
    ++initCalls;
    assert(!initialized);
    if (failure == INIT) return CY_ERROR_DRIVER_INIT_FAILED;
    initialized = true;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyLibraryExit(void) {
    ++exitCalls;
    assert(initialized && !opened);
    if (failExit) return CY_ERROR_REQUEST_FAILED;
    initialized = false;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyGetListofDevices(UINT8 *count) {
    ++enumCalls;
    assert(initialized);
    if (failure == ENUMERATE) return CY_ERROR_REQUEST_FAILED;
    *count = failure == EMPTY ? 0 : 1;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyGetDeviceInfo(UINT8 index, CY_DEVICE_INFO *info) {
    assert(initialized && index == 0);
    if (failure == INFO) return CY_ERROR_DEVICE_INFO_FETCH_FAILED;
    if (failure == ACCESS) return CY_ERROR_ACCESS_DENIED;
    info->numInterfaces = 1;
    info->deviceType[0] = failure == NO_I2C ? CY_TYPE_UART : CY_TYPE_I2C;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyOpen(UINT8 device, UINT8 interface, CY_HANDLE *handle) {
    assert(initialized && !opened && device == 0 && interface == 0);
    if (failure == OPEN) return CY_ERROR_DRIVER_OPEN_FAILED;
    *handle = &fakeHandle;
    opened = true;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyClose(CY_HANDLE handle) {
    ++closeCalls;
    assert(initialized && opened && handle == &fakeHandle);
    opened = false;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CySetI2cConfig(CY_HANDLE handle, CY_I2C_CONFIG *config) {
    assert(initialized && opened && handle == &fakeHandle);
    assert(config->frequency == 100000 && config->isMaster);
    return failure == CONFIG ? CY_ERROR_REQUEST_FAILED : CY_SUCCESS;
}
CY_RETURN_STATUS CySetGpioValue(CY_HANDLE handle, UINT8 gpio, UINT8 value) {
    assert(initialized && opened && handle == &fakeHandle);
    (void)gpio; (void)value;
    return failure == GPIO ? CY_ERROR_REQUEST_FAILED : CY_SUCCESS;
}
CY_RETURN_STATUS CyGetGpioValue(CY_HANDLE handle, UINT8 gpio, UINT8 *value) {
    (void)handle; (void)gpio; *value = 1;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyI2cReset(CY_HANDLE handle, BOOL read) {
    (void)handle; (void)read;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyI2cWrite(CY_HANDLE handle, CY_I2C_DATA_CONFIG *config,
                          CY_DATA_BUFFER *buffer, UINT32 timeout) {
    (void)handle; (void)config; (void)timeout;
    buffer->transferCount = buffer->length;
    return CY_SUCCESS;
}
CY_RETURN_STATUS CyI2cRead(CY_HANDLE handle, CY_I2C_DATA_CONFIG *config,
                         CY_DATA_BUFFER *buffer, UINT32 timeout) {
    return CyI2cWrite(handle, config, buffer, timeout);
}

static void failedConnection(enum Failure scenario, const char *operation) {
    failure = scenario;
    const unsigned previousExits = exitCalls;
    assert(!CYPRESS_I2C_ConnectToCyI2C());
    assert(!CYPRESS_I2C_IsConnected() && !initialized && !opened);
    assert(strstr(CYPRESS_I2C_LastError(), operation));
    assert(exitCalls == previousExits + (scenario == INIT ? 0 : 1));
}

int main(void) {
    assert(CY_ERROR_REQUEST_FAILED == 6);
    assert(CYPRESS_I2C_Disconnect() && initCalls == 0 && exitCalls == 0);
    failedConnection(INIT, "CyLibraryInit");
    assert(enumCalls == 0);
    failedConnection(ENUMERATE, "CyGetListofDevices");
    failedConnection(EMPTY, "No Cypress");
    failedConnection(INFO, "CyGetDeviceInfo");
    failedConnection(ACCESS, "USB access denied");
    failedConnection(NO_I2C, "No accessible I2C");
    failedConnection(OPEN, "CyOpen");
    const unsigned beforeConfigClose = closeCalls;
    failedConnection(CONFIG, "CySetI2cConfig");
    assert(closeCalls == beforeConfigClose + 1);

    failure = NONE;
    assert(CYPRESS_I2C_ConnectToCyI2C() && initialized && opened);
    const unsigned beforeReconnect = initCalls;
    assert(CYPRESS_I2C_ConnectToCyI2C());
    assert(initCalls == beforeReconnect + 1);
    assert(CYPRESS_I2C_Disconnect() && !initialized && !opened);
    const unsigned beforeSecondDisconnect = exitCalls;
    assert(CYPRESS_I2C_Disconnect() && exitCalls == beforeSecondDisconnect);

    assert(CYPRESS_I2C_ConnectToCyI2C());
    failure = GPIO;
    assert(!CYPRESS_I2C_Disconnect() && !initialized && !opened);

    failure = NONE;
    assert(CYPRESS_I2C_ConnectToCyI2C());
    failExit = true;
    assert(!CYPRESS_I2C_Disconnect() && initialized && !opened);
    assert(strstr(CYPRESS_I2C_LastError(), "CyLibraryExit"));
    failExit = false;
    assert(CYPRESS_I2C_Disconnect() && !initialized);

    failure = ENUMERATE;
    failExit = true;
    assert(!CYPRESS_I2C_ConnectToCyI2C());
    assert(strstr(CYPRESS_I2C_LastError(), "CyGetListofDevices"));
    failExit = false;
    assert(CYPRESS_I2C_Disconnect());
    puts("Cypress init/cleanup/reconnect/failure regression passed (no hardware).");
    return 0;
}
