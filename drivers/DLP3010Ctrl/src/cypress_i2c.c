/*------------------------------------------------------------------------------
 * Copyright (c) 2019 Texas Instruments Incorporated - http://www.ti.com/
 *------------------------------------------------------------------------------
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions
 *  are met:
 *
 *    Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 *    Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the
 *    distribution.
 *
 *    Neither the name of Texas Instruments Incorporated nor the names of
 *    its contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 *  "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 *  LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 *  A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 *  OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *  SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *  LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 *  DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *  THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *  (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 *  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * \file
 * \brief  Sample code for I2C communication via Cypress USB-Serial
 *         Bridge Controller.
 *
 */

#ifndef _WIN32
#include <time.h>
#include <unistd.h>
#endif
#include "cypress_i2c.h"
#ifdef _WIN32
/* The bundled Windows DLL uses Win32 BOOL (32 bits), not C99 bool.
   Its I2C entry points read flags at offsets 4/8 and 8/12 respectively.
   Adapt only this SDK boundary; keep the vendor header and Linux ABI intact. */
#define BOOL int32_t
#endif
#include "CyUSBSerial.h"
#ifdef _WIN32
#undef BOOL
#include <stddef.h>
/* C99-compatible compile-time checks against the shipped Windows DLL ABI. */
typedef char CyDataConfigAbiCheck[
    sizeof(CY_I2C_DATA_CONFIG) == 12 &&
    offsetof(CY_I2C_DATA_CONFIG, isStopBit) == 4 &&
    offsetof(CY_I2C_DATA_CONFIG, isNakBit) == 8 ? 1 : -1];
typedef char CyI2cConfigAbiCheck[
    sizeof(CY_I2C_CONFIG) == 16 &&
    offsetof(CY_I2C_CONFIG, isMaster) == 8 &&
    offsetof(CY_I2C_CONFIG, isClockStretch) == 12 ? 1 : -1];
#endif
#include "time.h"
#include <stdio.h>
#include <string.h>

#define REQUEST_I2C_ACCESS_GPIO    5
#define I2C_ACCESS_GRANTED_GPIO    6
#define START_I2C_TRANSACTION_GPIO 9
#define I2C_CLOCK_FREQUENCY_HZ     100000
#define DLP_I2C_SLAVE_ADDRESS      (0X36 >> 1)
#define I2C_TIMEOUT_MILLISECONDS   2000

/* Keep Windows API declarations separate from the Cypress SDK boundary. */
#ifdef _WIN32
extern uint64_t CYPRESS_MonotonicMilliseconds(void);
extern void CYPRESS_SleepOneMillisecond(void);
#endif

static CY_HANDLE          s_Handle;
static CY_I2C_DATA_CONFIG s_DataConfig;
static char s_LastError[256];
#ifndef _WIN32
static bool s_LibraryInitialized = false;
#endif

const char* CYPRESS_I2C_LastError(void) { return s_LastError; }

static void RecordError(const char* operation, CY_RETURN_STATUS status)
{
    snprintf(s_LastError, sizeof(s_LastError), "%s: Cypress status=%d", operation, (int)status);
#ifndef _WIN32
    if (status == CY_ERROR_ACCESS_DENIED)
        snprintf(s_LastError, sizeof(s_LastError),
                 "%s: Cypress status=%d; USB access denied, check projector udev permissions",
                 operation, (int)status);
#endif
}

#ifndef _WIN32
static bool ReleaseLibrary(void)
{
    if (!s_LibraryInitialized) return true;
    const CY_RETURN_STATUS status = CyLibraryExit();
    if (status != CY_SUCCESS) {
        RecordError("CyLibraryExit", status);
        return false;
    }
    s_LibraryInitialized = false;
    return true;
}
#endif

static uint64_t MonotonicMilliseconds(void)
{
#ifdef _WIN32
    return CYPRESS_MonotonicMilliseconds();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + (uint64_t)now.tv_nsec / 1000000;
#endif
}

bool CYPRESS_I2C_IsConnected() { return s_Handle != NULL; }

bool CYPRESS_I2C_Disconnect()
{
    bool disconnected = true;
    if (s_Handle != NULL) {
        /* Always attempt both GPIO releases and the close, even on USB errors. */
        const bool requestReleased = CYPRESS_I2C_SetCyGpio(REQUEST_I2C_ACCESS_GPIO, 0);
        const bool transactionReleased = CYPRESS_I2C_SetCyGpio(START_I2C_TRANSACTION_GPIO, 0);
        const bool closed = CyClose(s_Handle) == CY_SUCCESS;
        s_Handle = NULL;
        disconnected = requestReleased && transactionReleased && closed;
    }
#ifndef _WIN32
    const bool released = ReleaseLibrary();
    return disconnected && released;
#else
    return disconnected;
#endif
}
void CYPRESS_I2C_SetStopBit(bool enabled)
{
    s_DataConfig.isStopBit = enabled;
}


/* Gets the handle of the connected Cypress USB-Serial bridge controller */
bool GetCyI2CHandle(CY_HANDLE* Handle)
{
    CY_RETURN_STATUS Status;
    CY_DEVICE_INFO   DeviceInfo;
    uint8_t          NumDevices = 0;
    uint8_t          DeviceIdx;
    uint8_t          InterfaceIdx;

    Status = CyGetListofDevices(&NumDevices);
    if ((Status != CY_SUCCESS) || (NumDevices == 0))
    {
        if (Status != CY_SUCCESS) RecordError("CyGetListofDevices", Status);
        else snprintf(s_LastError, sizeof(s_LastError), "No Cypress USB-Serial devices detected");
        return false;
    }

    snprintf(s_LastError, sizeof(s_LastError), "No accessible I2C interface in %u Cypress devices", (unsigned)NumDevices);
    for (DeviceIdx = 0; DeviceIdx < NumDevices; DeviceIdx++)
    {
        memset(&DeviceInfo, 0, sizeof(DeviceInfo));
        Status = CyGetDeviceInfo(DeviceIdx, &DeviceInfo);
        if (Status != CY_SUCCESS)
        {
            RecordError("CyGetDeviceInfo", Status);
            continue;
        }

        for (InterfaceIdx = 0; InterfaceIdx < DeviceInfo.numInterfaces && InterfaceIdx < CY_MAX_DEVICE_INTERFACE; InterfaceIdx++)
        {
            if (DeviceInfo.deviceType[InterfaceIdx] == CY_TYPE_I2C)
            {
                Status = CyOpen(DeviceIdx, InterfaceIdx, Handle);
                if (Status == CY_SUCCESS)
                {
                    return true;
                }
                RecordError("CyOpen (exit other projector applications first)", Status);
            }
        }
    }

	//printf("Get I2C Handle Error %d!!! \n", Status);
	return false;
}

bool CYPRESS_I2C_GetCyGpio(uint8_t GpioNum, uint8_t* Value)
{
    const CY_RETURN_STATUS status = CyGetGpioValue(s_Handle, GpioNum, Value);
    if (status != CY_SUCCESS) RecordError("CyGetGpioValue", status);
    return status == CY_SUCCESS;
}

bool CYPRESS_I2C_SetCyGpio(uint8_t GpioNum, uint8_t Value)
{
    const CY_RETURN_STATUS status = CySetGpioValue(s_Handle, GpioNum, Value);
    if (status != CY_SUCCESS) RecordError("CySetGpioValue", status);
    return status == CY_SUCCESS;
}


bool CYPRESS_I2C_RequestI2CBusAccess()
{
    uint8_t Value     = 0;
    const uint64_t StartTime = MonotonicMilliseconds();
    if (s_Handle == NULL) {
        snprintf(s_LastError, sizeof(s_LastError), "I2C bus request without a USB handle");
        return false;
    }
    snprintf(s_LastError, sizeof(s_LastError), "GPIO6 did not grant I2C access within %u ms", I2C_TIMEOUT_MILLISECONDS);

    if (!CYPRESS_I2C_SetCyGpio(REQUEST_I2C_ACCESS_GPIO, 1))
    {
		//printf("Request I2C Start Error \n");
		return false;
    }

    /* The original time(NULL) comparison interpreted 2000 milliseconds as
       2000 seconds, which could stall GUI shutdown on a powered-off DLP. */
    while ((MonotonicMilliseconds() - StartTime) < I2C_TIMEOUT_MILLISECONDS)
    {
        if (!CYPRESS_I2C_GetCyGpio(I2C_ACCESS_GRANTED_GPIO, &Value))
        {
            break;
        }

        if (Value == 1)
        {
            if (!CYPRESS_I2C_SetCyGpio(START_I2C_TRANSACTION_GPIO, 1))
            {
                break;
            }

            CY_RETURN_STATUS status = CyI2cReset(s_Handle, false);
            if (status != CY_SUCCESS) { RecordError("CyI2cReset write", status); return false; }
            status = CyI2cReset(s_Handle, true);
            if (status != CY_SUCCESS) { RecordError("CyI2cReset read", status); return false; }

            s_LastError[0] = '\0';
            return true;
        }
#ifdef _WIN32
        CYPRESS_SleepOneMillisecond();
#else
        usleep(1000);
#endif
    }

	//printf("Request I2C End Error \n");
	return false;
}

bool CYPRESS_I2C_RelinquishI2CBusAccess()
{
    return CYPRESS_I2C_SetCyGpio(REQUEST_I2C_ACCESS_GPIO, 0)
        && CYPRESS_I2C_SetCyGpio(START_I2C_TRANSACTION_GPIO, 0);
}

bool CYPRESS_I2C_WriteI2C(uint32_t WriteDataLength, uint8_t* WriteData)
{
    CY_DATA_BUFFER   WriteBuffer;
    CY_RETURN_STATUS Status;

    WriteBuffer.buffer        = WriteData;
    WriteBuffer.length        = WriteDataLength;
    WriteBuffer.transferCount = 0;

    Status = CyI2cWrite(s_Handle,
                        &s_DataConfig,
                        &WriteBuffer,
                        I2C_TIMEOUT_MILLISECONDS);
    printf("[I2C TX] opcode=0x%02X address7=0x%02X status=%d transferred=%lu/%lu stop=%d\n",
           WriteDataLength ? WriteData[0] : 0, s_DataConfig.slaveAddress, Status,
           (unsigned long)WriteBuffer.transferCount, (unsigned long)WriteDataLength,
           s_DataConfig.isStopBit);
    if (WriteDataLength == 7 && WriteData[0] == 0x54)
    {
        const unsigned red = (unsigned)WriteData[1] | ((unsigned)WriteData[2] << 8);
        const unsigned green = (unsigned)WriteData[3] | ((unsigned)WriteData[4] << 8);
        const unsigned blue = (unsigned)WriteData[5] | ((unsigned)WriteData[6] << 8);
        printf("[LED TX] R=%u G=%u B=%u raw bytes=%02X %02X %02X %02X %02X %02X\n",
               red, green, blue, WriteData[1], WriteData[2], WriteData[3],
               WriteData[4], WriteData[5], WriteData[6]);
    }
    if (Status != CY_SUCCESS || WriteBuffer.transferCount != WriteDataLength)
    {
        snprintf(s_LastError, sizeof(s_LastError), "CyI2cWrite opcode=0x%02X: Cypress status=%d transferred=%lu/%lu",
                 WriteDataLength ? WriteData[0] : 0, (int)Status,
                 (unsigned long)WriteBuffer.transferCount, (unsigned long)WriteDataLength);
		CyI2cReset(s_Handle, false);
        CyI2cReset(s_Handle, true);
		return false;
    }

    return true;
}

bool CYPRESS_I2C_ReadI2C(uint32_t ReadDataLength, uint8_t* ReadData)
{
    CY_DATA_BUFFER   ReadBuffer;
    CY_RETURN_STATUS Status;

    ReadBuffer.buffer        = ReadData;
    ReadBuffer.length        = ReadDataLength;
    ReadBuffer.transferCount = 0;

    Status = CyI2cRead(s_Handle,
                       &s_DataConfig,
                       &ReadBuffer,
                       I2C_TIMEOUT_MILLISECONDS);
    printf("[I2C RX] address7=0x%02X status=%d transferred=%lu/%lu stop=%d finalNak=%d\n",
           s_DataConfig.slaveAddress, Status, (unsigned long)ReadBuffer.transferCount,
           (unsigned long)ReadDataLength, s_DataConfig.isStopBit, s_DataConfig.isNakBit);
    if (Status != CY_SUCCESS || ReadBuffer.transferCount != ReadDataLength)
    {
        snprintf(s_LastError, sizeof(s_LastError), "CyI2cRead: Cypress status=%d transferred=%lu/%lu",
                 (int)Status, (unsigned long)ReadBuffer.transferCount, (unsigned long)ReadDataLength);
		CyI2cReset(s_Handle, false);
        CyI2cReset(s_Handle, true);
		return false;
    }

    return true;
}

bool CYPRESS_I2C_ConnectToCyI2C()
{
    CY_RETURN_STATUS Status;
    CY_I2C_CONFIG I2CConfig = {0};
    s_LastError[0] = '\0';
    if (s_Handle != NULL && !CYPRESS_I2C_Disconnect()) return false;
#ifndef _WIN32
    /* The Linux SDK rejects enumeration with CY_ERROR_REQUEST_FAILED (6)
       until CyLibraryInit has initialized its libusb context. */
    if (!s_LibraryInitialized) {
        Status = CyLibraryInit();
        if (Status != CY_SUCCESS) {
            RecordError("CyLibraryInit", Status);
            return false;
        }
        s_LibraryInitialized = true;
    }
#endif

    if (!GetCyI2CHandle(&s_Handle))
    {
        goto connection_failed;
    }

    I2CConfig.frequency      = I2C_CLOCK_FREQUENCY_HZ;
    I2CConfig.slaveAddress   = 0x30;
    I2CConfig.isMaster       = true;
    I2CConfig.isClockStretch = false;

    Status = CySetI2cConfig(s_Handle, &I2CConfig);
    if (Status != CY_SUCCESS)
    {
        RecordError("CySetI2cConfig", Status);
		//printf("Connect to I2C Error %d!!! \n", Status);
        goto connection_failed;
    }

    s_DataConfig.isNakBit     = true;
    s_DataConfig.isStopBit    = true;
    s_DataConfig.slaveAddress = DLP_I2C_SLAVE_ADDRESS;

    return true;

connection_failed:
    {
        char error[sizeof(s_LastError)];
        memcpy(error, s_LastError, sizeof(error));
        if (s_Handle != NULL) {
            CyClose(s_Handle);
            s_Handle = NULL;
        }
#ifndef _WIN32
        ReleaseLibrary();
#endif
        /* Cleanup must not hide the original enumeration/open/config error. */
        memcpy(s_LastError, error, sizeof(s_LastError));
        return false;
    }
}
