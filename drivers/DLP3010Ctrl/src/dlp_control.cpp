/**
 * @file    dlp_control.cpp
 * @brief   DLP3010 投影控制高层 API 实现
 *
 * 本模块封装了基于 DLPC34xx 的投影控制流程：
 *   - 初始化 I2C 通信与命令层
 *   - 从闪存加载图案顺序表
 *   - 播放一轮 / 循环播放 / 完全停止投影
 *   - 使能 / 禁用 Trigger Out 2（相机曝光同步）
 */

#include "dlp_control.h"

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <cmath>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "dlpc_common.h"
#include "dlpc34xx.h"
#include "cypress_i2c.h"

/*=============================================================================
 * I2C Buffers
 *=============================================================================*/
#define FLASH_WRITE_BLOCK_SIZE     1024
#define FLASH_READ_BLOCK_SIZE      256
#define MAX_WRITE_CMD_PAYLOAD      (FLASH_WRITE_BLOCK_SIZE + 8)
#define MAX_READ_CMD_PAYLOAD       (FLASH_READ_BLOCK_SIZE + 8)
/*
 * DLPC3478 command 0x54 takes a 10-bit DLPA3000 IDAC code, not mA.
 * The official DLP3010/DLPA3000 configuration specifies Rlim = 25 mOhm.
 * At that value, full scale is 150 mV / 25 mOhm = 6 A.
 */
#define LED_RLIM_OHMS              0.025f
#define DEFAULT_LED_CURRENT_MA     999.0f

static uint8_t s_WriteBuffer[MAX_WRITE_CMD_PAYLOAD];
static uint8_t s_ReadBuffer[MAX_READ_CMD_PAYLOAD];
static unsigned s_ReadDelayMs = 0;
static bool s_RepeatedStart = false;
static bool s_Connected = false;
static float s_RedLedMa = DEFAULT_LED_CURRENT_MA;
static float s_GreenLedMa = DEFAULT_LED_CURRENT_MA;
static float s_BlueLedMa = DEFAULT_LED_CURRENT_MA;

void SetLedCurrentMilliAmps(float redMa, float greenMa, float blueMa)
{
    s_RedLedMa = redMa < 0.0f ? 0.0f : redMa;
    s_GreenLedMa = greenMa < 0.0f ? 0.0f : greenMa;
    s_BlueLedMa = blueMa < 0.0f ? 0.0f : blueMa;
    printf("[LED] Application target set: R=%.1f G=%.1f B=%.1f mA\n",
           s_RedLedMa, s_GreenLedMa, s_BlueLedMa);
}

float LedCurrentIdacToMilliAmps(uint16_t idac)
{
    if (idac == 0) return 0.0f;
    if (idac > 1023) idac = 1023;
    const float maxMilliamps = 150.0f / LED_RLIM_OHMS;
    return ((float)(idac + 1) / 1024.0f) * maxMilliamps;
}

uint16_t LedCurrentMilliAmpsToIdac(float milliamps)
{
    const float maxMilliamps = 150.0f / LED_RLIM_OHMS;
    if (milliamps <= 0.0f) return 0;
    if (milliamps >= maxMilliamps) return 1023;

    /* I_mA = ((IDAC + 1) / 1024) * (150mV / Rlim). */
    const float code = milliamps / maxMilliamps * 1024.0f - 1.0f;
    return (uint16_t)(code + 0.5f);
}

static void WriteTargetLedCurrents(void)
{
    const uint16_t red = LedCurrentMilliAmpsToIdac(s_RedLedMa);
    const uint16_t green = LedCurrentMilliAmpsToIdac(s_GreenLedMa);
    const uint16_t blue = LedCurrentMilliAmpsToIdac(s_BlueLedMa);
    printf("[LED] Target=%g/%g/%g mA -> IDAC=%u/%u/%u (Rlim=%g ohm)\n",
           s_RedLedMa, s_GreenLedMa, s_BlueLedMa,
           (unsigned)red, (unsigned)green, (unsigned)blue, LED_RLIM_OHMS);
    /* Keep the requested current fixed; automatic CAIC can change it per image. */
    (void)DLPC34XX_WriteLedOutputControlMethod(DLPC34XX_LCM_MANUAL);
    (void)DLPC34XX_WriteRgbLedCurrent(red, green, blue);
}

uint32_t ApplyLedCurrentMilliAmps(float redMa, float greenMa, float blueMa)
{
    const float maxMilliamps = 150.0f / LED_RLIM_OHMS;
    if (!std::isfinite(redMa) || !std::isfinite(greenMa) || !std::isfinite(blueMa) ||
        redMa < 0.0f || greenMa < 0.0f || blueMa < 0.0f ||
        redMa > maxMilliamps || greenMa > maxMilliamps || blueMa > maxMilliamps)
        return FAIL;

    const uint16_t red = LedCurrentMilliAmpsToIdac(redMa);
    const uint16_t green = LedCurrentMilliAmpsToIdac(greenMa);
    const uint16_t blue = LedCurrentMilliAmpsToIdac(blueMa);
    uint32_t status = DLPC34XX_WriteLedOutputControlMethod(DLPC34XX_LCM_MANUAL);
    if (status != SUCCESS) return status;
    status = DLPC34XX_WriteRgbLedCurrent(red, green, blue);
    if (status != SUCCESS) return status;

    // Keep the applied values for PreparePatternProjection/PlayOnce later.
    s_RedLedMa = redMa;
    s_GreenLedMa = greenMa;
    s_BlueLedMa = blueMa;
    return SUCCESS;
}

uint32_t ApplyLedCurrentChannelMilliAmps(uint8_t channel, float currentMa)
{
    if (channel > 2 || !std::isfinite(currentMa) || currentMa < 0.0f ||
        currentMa > 150.0f / LED_RLIM_OHMS)
        return FAIL;

    // A channel-specific UI write must preserve the other channels' actual
    // hardware codes. The software defaults may differ from device readback.
    uint16_t red = 0, green = 0, blue = 0;
    uint32_t status = DLPC34XX_ReadRgbLedCurrent(&red, &green, &blue);
    if (status != SUCCESS) return status;

    const uint16_t requested = LedCurrentMilliAmpsToIdac(currentMa);
    if (channel == 0) red = requested;
    else if (channel == 1) green = requested;
    else blue = requested;

    status = DLPC34XX_WriteLedOutputControlMethod(DLPC34XX_LCM_MANUAL);
    if (status != SUCCESS) return status;
    status = DLPC34XX_WriteRgbLedCurrent(red, green, blue);
    if (status != SUCCESS) return status;

    s_RedLedMa = LedCurrentIdacToMilliAmps(red);
    s_GreenLedMa = LedCurrentIdacToMilliAmps(green);
    s_BlueLedMa = LedCurrentIdacToMilliAmps(blue);
    return SUCCESS;
}

/*=============================================================================
 * I2C Callbacks
 *=============================================================================*/

static uint32_t WriteI2C_Callback(uint16_t WriteDataLength,
                                  uint8_t* WriteData,
                                  DLPC_COMMON_CommandProtocolData_s* ProtocolData)
{
    (void)ProtocolData;
    bool Status = CYPRESS_I2C_WriteI2C(WriteDataLength, WriteData);
    return Status ? SUCCESS : FAIL;
}

static uint32_t ReadI2C_Callback(uint16_t WriteDataLength,
                                 uint8_t* WriteData,
                                 uint16_t ReadDataLength,
                                 uint8_t* ReadData,
                                 DLPC_COMMON_CommandProtocolData_s* ProtocolData)
{
    (void)ProtocolData;
    printf("[I2C Read Request] opcode=0x%02X requestBytes=%u responseBytes=%u\n",
           WriteDataLength ? WriteData[0] : 0, (unsigned)WriteDataLength,
           (unsigned)ReadDataLength);
    CYPRESS_I2C_SetStopBit(!s_RepeatedStart);
    bool Status = CYPRESS_I2C_WriteI2C(WriteDataLength, WriteData);
    CYPRESS_I2C_SetStopBit(true);
    if (Status != true) return FAIL;
    if (s_ReadDelayMs) {
#ifdef _WIN32
        Sleep(s_ReadDelayMs);
#else
        usleep(s_ReadDelayMs * 1000);
#endif
    }
    Status = CYPRESS_I2C_ReadI2C(ReadDataLength, ReadData);
    return Status ? SUCCESS : FAIL;
}

/*=============================================================================
 * 设备信息
 *=============================================================================*/

void PrintDeviceInfo(void)
{
    printf("\n========================================\n");
    printf("  DLP Controller Device Info\n");
    printf("========================================\n");

    DLPC34XX_ControllerDeviceId_e DeviceId = (DLPC34XX_ControllerDeviceId_e)0;
    uint32_t result = DLPC34XX_ReadControllerDeviceId(&DeviceId);

    if (result == SUCCESS) {
        printf("  Device ID      : 0x%02X\n", DeviceId);
        printf("  DLPC3478 check : %s (expected 0x0B)\n",
               DeviceId == 0x0B ? "PASS" : "MISMATCH");
        printf("  Connection     : OK\n");
    } else {
        printf("  Device ID      : N/A\n");
        printf("  Connection     : FAILED\n");
        printf("  Please check:\n");
        printf("    - USB cable is connected\n");
        printf("    - EVM is powered on\n");
        printf("    - Cypress driver is installed\n");
    }

    DLPC34XX_OperatingMode_e opMode;
    uint32_t modeResult = DLPC34XX_ReadOperatingModeSelect(&opMode);

    if (modeResult == SUCCESS) {
        const char* modeStr = "Unknown";
        switch (opMode) {
            case DLPC34XX_OM_TEST_PATTERN_GENERATOR: modeStr = "Test Pattern Generator"; break;
            case DLPC34XX_OM_SPLASH_SCREEN: modeStr = "Splash Screen"; break;
            case DLPC34XX_OM_SENS_INTERNAL_PATTERN: modeStr = "Internal Pattern (Sensing)"; break;
            case DLPC34XX_OM_SENS_SPLASH_PATTERN: modeStr = "Splash Pattern (Sensing)"; break;
            default: break;
        }
        printf("  Operating Mode : %s (0x%02X)\n", modeStr, opMode);
    } else {
        printf("  Operating Mode : N/A (read failed)\n");
    }

    printf("========================================\n\n");
}

bool ConfigureDlpReadTiming(DlpReadProbeLog log, void* context)
{
    const unsigned oldDelay = s_ReadDelayMs;
    const bool oldRepeatedStart = s_RepeatedStart;
    const unsigned delays[] = {0, 0, 1, 5, 20};
    const bool repeated[] = {false, true, false, false, false};
    for (unsigned test = 0; test < sizeof(delays) / sizeof(delays[0]); ++test) {
        s_ReadDelayMs = delays[test];
        s_RepeatedStart = repeated[test];
        char message[512];
        snprintf(message, sizeof(message), "I2C read probe: %s, delay=%u ms",
                 s_RepeatedStart ? "repeated-start" : "stop-start", s_ReadDelayMs);
        if (log) log(message, context);
        bool passed = true;
        // Two independent command/read transactions reject stale response bytes.
        for (unsigned attempt = 0; attempt < 2; ++attempt) {
            DLPC34XX_ControllerDeviceId_e id = (DLPC34XX_ControllerDeviceId_e)0;
            const uint32_t status = DLPC34XX_ReadControllerDeviceId(&id);
            if (status != SUCCESS || id != DLPC34XX_CDI_DLPC3478) {
                snprintf(message, sizeof(message), "ID read %u failed: status=%lu, ID=0x%02X; %s",
                         attempt + 1, (unsigned long)status, (unsigned)id, CYPRESS_I2C_LastError());
                if (log) log(message, context);
                passed = false;
                break;
            }
        }
        if (passed) {
            DLPC34XX_OperatingMode_e mode = (DLPC34XX_OperatingMode_e)0;
            uint32_t status = DLPC34XX_ReadOperatingModeSelect(&mode);
            if (status != SUCCESS) {
                snprintf(message, sizeof(message), "Mode read failed: status=%lu; %s",
                         (unsigned long)status, CYPRESS_I2C_LastError());
                if (log) log(message, context);
                passed = false;
            }
        }
        if (passed) {
            uint16_t red = 0, green = 0, blue = 0;
            const uint32_t status = DLPC34XX_ReadRgbLedCurrent(&red, &green, &blue);
            if (status != SUCCESS) {
                snprintf(message, sizeof(message), "LED register read failed: status=%lu; %s",
                         (unsigned long)status, CYPRESS_I2C_LastError());
                if (log) log(message, context);
                passed = false;
            }
        }
        if (passed) {
            if (log) log("I2C read timing verified: 2 matching IDs, mode and LED registers.", context);
            return true; // Keep this timing for all subsequent readbacks.
        }
    }
    s_ReadDelayMs = oldDelay;
    s_RepeatedStart = oldRepeatedStart;
    CYPRESS_I2C_SetStopBit(true);
    if (log) log("No I2C read timing passed validation; connection refused.", context);
    return false;
}

bool DiagnoseDlpReads(void)
{
    InitConnectionAndCommandLayer();
    if (!s_Connected) return false;
    if (!CYPRESS_I2C_RequestI2CBusAccess()) {
        printf("[Probe] Bus acquisition failed.\n");
        return false;
    }
    const unsigned delays[] = {0, 1, 5, 20, 0};
    bool anyPassed = false;
    for (unsigned test = 0; test < 5; ++test) {
        s_ReadDelayMs = delays[test];
        s_RepeatedStart = test == 4;
        printf("\n[Probe] mode=%s delayMs=%u\n",
               s_RepeatedStart ? "repeated-start" : "stop-start", s_ReadDelayMs);
        bool passed = true;
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            DLPC34XX_ControllerDeviceId_e id = (DLPC34XX_ControllerDeviceId_e)0;
            const uint32_t status = DLPC34XX_ReadControllerDeviceId(&id);
            printf("[Probe] ID attempt=%u status=%lu value=0x%02X expected=0x0B\n",
                   attempt + 1, (unsigned long)status, (unsigned)id);
            if (status != SUCCESS || id != 0x0B) passed = false;
        }
        DLPC34XX_OperatingMode_e mode = (DLPC34XX_OperatingMode_e)0;
        const uint32_t modeStatus = DLPC34XX_ReadOperatingModeSelect(&mode);
        printf("[Probe] OperatingMode status=%lu value=0x%02X\n",
               (unsigned long)modeStatus, (unsigned)mode);
        const auto led = ReadLedCurrent("Probe (no LED writes)");
        passed = passed && modeStatus == SUCCESS && led.valid;
        printf("[Probe] RESULT=%s\n", passed ? "PASS" : "FAIL");
        anyPassed = anyPassed || passed;
    }
    s_ReadDelayMs = 0;
    s_RepeatedStart = false;
    CYPRESS_I2C_SetStopBit(true);
    const bool released = CYPRESS_I2C_RelinquishI2CBusAccess();
    printf("[Probe] Complete. anyPassed=%d busReleased=%d\n", anyPassed, released);
    return anyPassed && released;
}

/*=============================================================================
 * 初始化
 *=============================================================================*/

void InitConnectionAndCommandLayer(void)
{
    printf("[Init] Initializing I2C communication...\n");

    DLPC_COMMON_InitCommandLibrary(s_WriteBuffer,
                                   sizeof(s_WriteBuffer),
                                   s_ReadBuffer,
                                   sizeof(s_ReadBuffer),
                                   WriteI2C_Callback,
                                   ReadI2C_Callback);

    bool connected = CYPRESS_I2C_ConnectToCyI2C();
    s_Connected = connected;
    if (!connected) {
        printf("[Init] WARNING: Failed to connect to I2C device!\n");
        printf("[Init] Please check USB connection and power.\n");
        return;
    }

    printf("[Init] I2C connected.\n");
    // Controller reads require bus ownership; the caller acquires it next.
    printf("[Init] Done.\n");
}

DlpLedCurrentReading ReadLedCurrent(const char* stage)
{
    DlpLedCurrentReading reading = {};
    const uint32_t status = DLPC34XX_ReadRgbLedCurrent(
        &reading.red, &reading.green, &reading.blue);
    const char* label = stage ? stage : "Current";
    if (status != 0) {
        fprintf(stderr, "[LED] %s: read FAILED, status=%lu; values unavailable.\n",
                label, (unsigned long)status);
        return reading;
    }
    reading.valid = true;
    printf("[LED] %s: R=%u G=%u B=%u (raw IDAC values, NOT mA)\n",
           label, (unsigned)reading.red, (unsigned)reading.green,
           (unsigned)reading.blue);
    return reading;
}

void PrintLedCurrentComparison(DlpLedCurrentReading before,
                               DlpLedCurrentReading after)
{
    if (!before.valid || !after.valid) {
        fprintf(stderr, "[LED] Comparison unavailable: a read failed.\n");
        return;
    }
    const bool changed = before.red != after.red ||
                         before.green != after.green || before.blue != after.blue;
    printf("[LED] Current settings %s; delta R=%d G=%d B=%d\n",
           changed ? "CHANGED" : "unchanged",
           (int)after.red - (int)before.red,
           (int)after.green - (int)before.green,
           (int)after.blue - (int)before.blue);
}

void LoadPatternOrderTableEntryfromFlash(void)
{
    DLPC34XX_PatternOrderTableEntry_s PatternOrderTableEntry = {0};
    DLPC34XX_WritePatternOrderTableEntry(DLPC34XX_WC_RELOAD_FROM_FLASH,
                                         &PatternOrderTableEntry);
}

static void WaitForSeconds(uint32_t Seconds)
{
#ifdef _WIN32
    Sleep(Seconds * 1000);
#else
    sleep(Seconds);
#endif
}

/*=============================================================================
 * 投影控制
 *=============================================================================*/

void StopProjection(void)
{
    printf("[StopProjection] Complete stop...\n");

    // 1. 停止内部图案序列
    DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_STOP, 0);

    // 2. 切换到 Splash Screen 模式
    DLPC34XX_WriteOperatingModeSelect(DLPC34XX_OM_SPLASH_SCREEN);

    // 3. 关闭所有 LED
    DLPC34XX_WriteRgbLedCurrent(0, 0, 0);

    // 4. 短暂延时确保命令被处理
    WaitForSeconds(1);

    printf("[StopProjection] Projection stopped. All LEDs off.\n");
}

void PreparePatternProjection(void)
{
    printf("[PreparePatternProjection] Setting LED current and switching to internal pattern mode...\n");

    // 设置 LED 电流（可按需调整）
    WriteTargetLedCurrents();

    // 只切模式，不启动序列：此刻没有图案在显示，也就不会产生图案触发
    DLPC34XX_WriteOperatingModeSelect(DLPC34XX_OM_SENS_INTERNAL_PATTERN);

    // 模式切换需要一定时间生效，等待其稳定（同时让 Splash 的 VSYNC 彻底结束）
    WaitForSeconds(1);

    printf("[PreparePatternProjection] Ready. Sequence NOT started yet.\n");
}

bool StartPatternSequence(void)
{
    printf("[StartPatternSequence] Starting pattern sequence (Run Once)...\n");

    const auto status = DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_START, 0x00);
    if (status != SUCCESS) {
        printf("[StartPatternSequence] Failed, status=%u\n", (unsigned)status);
        return false;
    }

    printf("[StartPatternSequence] Started. Will auto-stop after one cycle.\n");
    return true;
}

bool ResetPatternSequence(void)
{
    if (DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_STOP, 0) != SUCCESS)
        return false;
    DLPC34XX_PatternOrderTableEntry_s entry = {};
    return DLPC34XX_WritePatternOrderTableEntry(DLPC34XX_WC_RELOAD_FROM_FLASH, &entry) == SUCCESS;
}

void PlayOnce(void)
{
    printf("[PlayOnce] Starting pattern sequence (Run Once)...\n");

    // 设置 LED 电流（可按需调整）
    WriteTargetLedCurrents();

    DLPC34XX_WriteOperatingModeSelect(DLPC34XX_OM_SENS_INTERNAL_PATTERN);
    DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_START, 0x00);

    printf("[PlayOnce] Started. Will auto-stop after one cycle.\n");
}

void PlayContinually(void)
{
    printf("[PlayContinually] Starting pattern sequence (Run Continually)...\n");

    // 设置 LED 电流（可按需调整）
    WriteTargetLedCurrents();

    DLPC34XX_WriteOperatingModeSelect(DLPC34XX_OM_SENS_INTERNAL_PATTERN);
    DLPC34XX_WriteInternalPatternControl(DLPC34XX_PC_START, 0xFF);

    printf("[PlayContinually] Started. Running until stopped.\n");
}

/*=============================================================================
 * 触发同步
 *=============================================================================*/

bool EnableTriggerOut2(void)
{
    printf("[EnableTriggerOut2] Enabling Trigger Out 2...\n");
    const auto status = DLPC34XX_WriteTriggerOutConfiguration(
        DLPC34XX_TT_TRIGGER2,
        DLPC34XX_TE_ENABLE,
        DLPC34XX_TI_NOT_INVERTED,
        0
    );
    if (status != SUCCESS) {
        printf("[EnableTriggerOut2] Failed, status=%u\n", (unsigned)status);
        return false;
    }
    printf("[EnableTriggerOut2] Enabled.\n");
    return true;
}

void DisableTriggerOut2(void)
{
    printf("[DisableTriggerOut2] Disabling Trigger Out 2...\n");
    DLPC34XX_WriteTriggerOutConfiguration(
        DLPC34XX_TT_TRIGGER2,
        DLPC34XX_TE_DISABLE,
        DLPC34XX_TI_NOT_INVERTED,
        0
    );
    printf("[DisableTriggerOut2] Disabled.\n");
}
