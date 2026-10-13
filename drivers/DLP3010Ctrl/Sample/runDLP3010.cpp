/*------------------------------------------------------------------------------
 * DLPC34XX 交互式调试控制台
 *
 * 投影控制核心逻辑已封装到 dlp_core 库（见 include/dlp_control.h），
 * 本文件提供交互菜单与各类读回状态的调试功能，便于单独排查投影仪问题：
 *   - 播放一轮 / 连续播放 / 停止投影
 *   - 触发输出（Trigger Out 1/2）使能 / 禁用
 *   - 从闪存加载图案顺序表
 *   - 读取设备信息 / 系统状态 / 图案状态 / 图案顺序表 / 触发配置
 *   - 手动设置 LED 电流（单独验证光源是否正常）
 *------------------------------------------------------------------------------
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include "dlp_control.h"
#include "cypress_i2c.h"
#include "dlpc_common.h"
#include "dlpc34xx.h"

/*=============================================================================
 * 调试：读取各类状态
 *=============================================================================*/

static void PrintSystemStatus(void)
{
    printf("\n---- System Status ----\n");

    DLPC34XX_ShortStatus_s shortStatus;
    if (DLPC34XX_ReadShortStatus(&shortStatus) != SUCCESS) {
        printf("  [Error] ReadShortStatus failed\n");
    } else {
        printf("  System Initialized : %s\n",
               shortStatus.SystemInitialized == DLPC34XX_SI_COMPLETE ? "Complete" : "Not Complete");
        printf("  Communication Error: %s\n",
               shortStatus.CommunicationError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  System Error       : %s\n",
               shortStatus.SystemError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  Flash Error        : %s\n",
               shortStatus.FlashError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  Sensing Seq Error  : %s\n",
               shortStatus.SensingSequenceError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  Application        : %s\n",
               shortStatus.Application == DLPC34XX_A_MAIN_APP ? "Main App" : "Boot App");
    }

    DLPC34XX_SystemStatus_s sysStatus;
    if (DLPC34XX_ReadSystemStatus(&sysStatus) != SUCCESS) {
        printf("  [Error] ReadSystemStatus failed\n");
    } else {
        printf("  DMD Device Error   : %s\n",
               sysStatus.DmdDeviceError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  Red   LED          : %s (%s)\n",
               sysStatus.RedLedEnableState == DLPC34XX_LS_LED_ON ? "ON" : "OFF",
               sysStatus.RedLedError == DLPC34XX_E_NO_ERROR ? "OK" : "ERR");
        printf("  Green LED          : %s (%s)\n",
               sysStatus.GreenLedEnableState == DLPC34XX_LS_LED_ON ? "ON" : "OFF",
               sysStatus.GreenLedError == DLPC34XX_E_NO_ERROR ? "OK" : "ERR");
        printf("  Blue  LED          : %s (%s)\n",
               sysStatus.BlueLedEnableState == DLPC34XX_LS_LED_ON ? "ON" : "OFF",
               sysStatus.BlueLedError == DLPC34XX_E_NO_ERROR ? "OK" : "ERR");
        printf("  Sequence Error     : %s\n",
               sysStatus.SequenceError == DLPC34XX_E_NO_ERROR ? "None" : "ERROR");
        printf("  Sequence Abort     : %s\n",
               sysStatus.SequenceAbortError == DLPC34XX_E_NO_ERROR ? "None" : "ABORT");
        printf("  DC Power Supply    : %s\n",
               sysStatus.DcPowerSupply == DLPC34XX_PS_SUPPLY_VOLTAGE_NORMAL ? "Normal" : "LOW");
        printf("  Sensing Error      : %u\n", (unsigned)sysStatus.SensingError);
        printf("  Controller Config  : %s\n",
               sysStatus.ControllerConfiguration == DLPC34XX_CC_SINGLE ? "Single" : "Dual");
        printf("  Master/Slave       : %s\n",
               sysStatus.MasterOrSlaveOperation == DLPC34XX_MOSO_MASTER ? "Master" : "Slave");
        printf("  Watchdog Timeout   : %s\n",
               sysStatus.WatchdogTimerTimeout == DLPC34XX_WT_NO_TIMEOUT ? "No" : "TIMEOUT");
    }
    printf("----------------------\n");
}

static void PrintPatternStatus(void)
{
    printf("\n---- Pattern Status ----\n");

    DLPC34XX_InternalPatternStatus_s st;
    if (DLPC34XX_ReadInternalPatternStatus(&st) != SUCCESS) {
        printf("  [Error] ReadInternalPatternStatus failed\n");
    } else {
        printf("  Pattern Ready       : %s\n",
               st.PatternReadyStatus == DLPC34XX_PRS_READY ? "Ready" : "Not Ready");
        printf("  Order Table Entries : %u\n", (unsigned)st.NumPatOrderTableEntries);
        printf("  Current Entry Index : %u\n", (unsigned)st.CurrentPatOrderEntryIndex);
        printf("  Current Pat Set     : %u\n", (unsigned)st.CurrentPatSetIndex);
        printf("  Patterns In Set     : %u\n", (unsigned)st.NumPatInCurrentPatSet);
        printf("  Displayed From Set  : %u\n", (unsigned)st.NumPatDisplayedFromPatSet);
        printf("  Next Pat Set        : %u\n", (unsigned)st.NextPatSetIndex);
    }
    printf("------------------------\n");
}

static void PrintPatternOrderTable(void)
{
    printf("\n---- Pattern Order Table ----\n");

    DLPC34XX_InternalPatternStatus_s st;
    if (DLPC34XX_ReadInternalPatternStatus(&st) != SUCCESS) {
        printf("  [Error] Cannot read pattern status to get entry count\n");
        return;
    }

    unsigned count = st.NumPatOrderTableEntries;
    if (count > 255) count = 255;
    printf("  Total entries: %u\n", count);

    for (unsigned i = 0; i < count; ++i) {
        DLPC34XX_PatternOrderTableEntry_s e;
        if (DLPC34XX_ReadPatternOrderTableEntry((uint8_t)i, &e) != SUCCESS) {
            printf("  [%3u] read failed\n", i);
            continue;
        }
        printf("  [%3u] PatSet=%u Patterns=%u R/G/B=%u/%u/%u "
               "IllumTime=%u Pre=%u Post=%u Invert=0x%08X%08X\n",
               i,
               (unsigned)e.PatSetIndex,
               (unsigned)e.NumberOfPatternsToDisplay,
               (unsigned)e.RedIlluminator, (unsigned)e.GreenIlluminator, (unsigned)e.BlueIlluminator,
               (unsigned)e.IlluminationTime,
               (unsigned)e.PreIlluminationDarkTime,
               (unsigned)e.PostIlluminationDarkTime,
               (unsigned)e.PatternInvertMsword, (unsigned)e.PatternInvertLsword);
    }
    printf("-----------------------------\n");
}

static void PrintTriggerConfig(void)
{
    printf("\n---- Trigger Config ----\n");

    DLPC34XX_TriggerEnable_e inEn;
    DLPC34XX_TriggerPolarity_e inPol;
    if (DLPC34XX_ReadTriggerInConfiguration(&inEn, &inPol) != SUCCESS) {
        printf("  [Error] ReadTriggerInConfiguration failed\n");
    } else {
        printf("  Trigger In    : %s, %s\n",
               inEn == DLPC34XX_TE_ENABLE ? "Enabled" : "Disabled",
               inPol == DLPC34XX_TP_ACTIVE_HI ? "Active-High" : "Active-Low");
    }

    DLPC34XX_TriggerEnable_e outEn;
    DLPC34XX_TriggerInversion_e outInv;
    int32_t outDelay;

    if (DLPC34XX_ReadTriggerOutConfiguration(DLPC34XX_TT_TRIGGER1, &outEn, &outInv, &outDelay) != SUCCESS) {
        printf("  [Error] ReadTriggerOutConfiguration(Out1) failed\n");
    } else {
        printf("  Trigger Out 1 : %s, %s, delay=%d us\n",
               outEn == DLPC34XX_TE_ENABLE ? "Enabled" : "Disabled",
               outInv == DLPC34XX_TI_INVERTED ? "Inverted" : "Not Inverted",
               (int)outDelay);
    }

    if (DLPC34XX_ReadTriggerOutConfiguration(DLPC34XX_TT_TRIGGER2, &outEn, &outInv, &outDelay) != SUCCESS) {
        printf("  [Error] ReadTriggerOutConfiguration(Out2) failed\n");
    } else {
        printf("  Trigger Out 2 : %s, %s, delay=%d us\n",
               outEn == DLPC34XX_TE_ENABLE ? "Enabled" : "Disabled",
               outInv == DLPC34XX_TI_INVERTED ? "Inverted" : "Not Inverted",
               (int)outDelay);
    }

    DLPC34XX_TriggerEnable_e prEn;
    DLPC34XX_TriggerPolarity_e prPol;
    if (DLPC34XX_ReadPatternReadyConfiguration(&prEn, &prPol) != SUCCESS) {
        printf("  [Error] ReadPatternReadyConfiguration failed\n");
    } else {
        printf("  Pattern Ready : %s, %s\n",
               prEn == DLPC34XX_TE_ENABLE ? "Enabled" : "Disabled",
               prPol == DLPC34XX_TP_ACTIVE_HI ? "Active-High" : "Active-Low");
    }
    printf("------------------------\n");
}

static void SetLedCurrentFromInput(void)
{
    unsigned r, g, b;
    printf("[LED] Enter R G B current (0..1023, e.g. 1000 1000 1000): ");
    if (scanf("%u %u %u", &r, &g, &b) != 3) {
        printf("[LED] Invalid input.\n");
        while (getchar() != '\n') {}
        return;
    }
    while (getchar() != '\n') {}
    if (r > 1023) r = 1023;
    if (g > 1023) g = 1023;
    if (b > 1023) b = 1023;
    DLPC34XX_WriteRgbLedCurrent((uint16_t)r, (uint16_t)g, (uint16_t)b);
    printf("[LED] Set R=%u G=%u B=%u\n", r, g, b);
}

/*=============================================================================
 * 交互菜单
 *=============================================================================*/

void PrintMenu(void)
{
    printf("\n========================================\n");
    printf("  DLPC34XX Pattern Projection Debug Console\n");
    printf("========================================\n");
    printf("  [1]  Run Once (auto-stop after one cycle)\n");
    printf("  [2]  Run Continually (loop until stopped)\n");
    printf("  [3]  Stop Projection (complete stop, no light)\n");
    printf("  [4]  Enable Trigger Out 2\n");
    printf("  [5]  Disable Trigger Out 2\n");
    printf("  [6]  Load Pattern Order Table from Flash\n");
    printf("  [7]  Show Device Info\n");
    printf("  [8]  Show System Status\n");
    printf("  [9]  Show Pattern Status\n");
    printf("  [10] Show Pattern Order Table\n");
    printf("  [11] Show Trigger Config\n");
    printf("  [12] Set LED Current (test light source)\n");
    printf("  [0]  Exit\n");
    printf("========================================\n");
    printf("Select an option: ");
}

bool InitHardware(void)
{
    printf("\n[Init] Initializing I2C...\n");
    InitConnectionAndCommandLayer();
    if (!CYPRESS_I2C_RequestI2CBusAccess()) {
        printf("[Init] ERROR: I2C bus access failed!\n");
        return false;
    }
    printf("[Init] I2C bus access granted.\n");
    return true;
}

void CleanupHardware(void)
{
    printf("\n[Cleanup] Releasing I2C bus...\n");
    CYPRESS_I2C_RelinquishI2CBusAccess();
    printf("[Cleanup] Done.\n");
}

/*=============================================================================
 * Main
 *=============================================================================*/

int main(void)
{
    int choice;
    bool trigger_enabled = false;

    printf("========================================\n");
    printf("DLPC34XX Pattern Projection Debug Console\n");
    printf("========================================\n");

    if (!InitHardware()) {
        system("pause");
        return -1;
    }

    printf("[Init] Loading pattern table from Flash...\n");
    LoadPatternOrderTableEntryfromFlash();
    printf("[Init] Pattern table loaded.\n");

    while (1) {
        PrintMenu();
        scanf("%d", &choice);
        while (getchar() != '\n') {}

        printf("\n");

        switch (choice) {
            case 0:
                printf("[Exit] Exiting...\n");
                StopProjection();
                CleanupHardware();
                printf("Goodbye!\n");
                system("pause");
                return 0;

            case 1:
                printf("[Run Once] Starting...\n");
                if (trigger_enabled) EnableTriggerOut2();
                PlayOnce();
                break;

            case 2:
                printf("[Run Continually] Starting...\n");
                if (trigger_enabled) EnableTriggerOut2();
                PlayContinually();
                break;

            case 3:
                StopProjection();
                break;

            case 4:
                EnableTriggerOut2();
                trigger_enabled = true;
                break;

            case 5:
                DisableTriggerOut2();
                trigger_enabled = false;
                break;

            case 6:
                LoadPatternOrderTableEntryfromFlash();
                printf("[Load] Pattern order table loaded from flash.\n");
                break;

            case 7:
                PrintDeviceInfo();
                break;

            case 8:
                PrintSystemStatus();
                break;

            case 9:
                PrintPatternStatus();
                break;

            case 10:
                PrintPatternOrderTable();
                break;

            case 11:
                PrintTriggerConfig();
                break;

            case 12:
                SetLedCurrentFromInput();
                break;

            default:
                printf("[Error] Invalid option.\n");
                break;
        }
    }

    CleanupHardware();
    system("pause");
    return 0;
}
