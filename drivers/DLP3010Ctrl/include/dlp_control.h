/**
 * @file    dlp_control.h
 * @brief   DLP3010 投影控制高层 API（初始化、播放、触发同步）
 *
 * 本头文件对应用层暴露 DLP3010（DLPC34xx）的常用控制接口，
 * 实现在 src/dlp_control.cpp，随 dlp_core 库一并编译链接。
 */

#ifndef DLP_CONTROL_H
#define DLP_CONTROL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 初始化 I2C 通信与命令层，并连接 DLP 控制器。
 */
void InitConnectionAndCommandLayer(void);

/**
 * @brief 从闪存加载图案顺序表（Pattern Order Table）。
 */
void LoadPatternOrderTableEntryfromFlash(void);

/**
 * @brief 完全停止投影：停止图案序列、切到 Splash 模式、关闭所有 LED。
 */
void StopProjection(void);

/**
 * @brief 准备投影（不启动序列）：设置 LED 电流并切换到内部图案模式。
 *
 * 与 PlayOnce 的区别：只切模式、不发出 PC_START，因此此刻不会产生图案触发。
 * 用途：把 Splash -> InternalPattern 的模式切换提前到相机 armed 之前完成，
 * 避免 Splash 模式下的 VSYNC 在相机 armed 后产生一个多余的过渡触发帧。
 */
void PreparePatternProjection(void);

/** Set target LED currents in mA; the driver converts them to DLPA3000 IDAC codes. */
void SetLedCurrentMilliAmps(float redMa, float greenMa, float blueMa);

/** Apply RGB LED current targets immediately without changing projector mode or
 * enabling the LED outputs. The values are retained for the next projection.
 * The caller must have initialized the command layer and acquired the I2C bus.
 * Returns the DLPC status code, or FAIL for invalid values.
 */
uint32_t ApplyLedCurrentMilliAmps(float redMa, float greenMa, float blueMa);

/** Update and apply one channel while retaining the other configured targets. */
uint32_t ApplyLedCurrentChannelMilliAmps(uint8_t channel, float currentMa);

/** Convert a DLPA3000 10-bit current code to mA using the DLP3010 Rlim value. */
float LedCurrentIdacToMilliAmps(uint16_t idac);

/** Convert mA to the nearest DLPA3000 10-bit current control code. */
uint16_t LedCurrentMilliAmpsToIdac(float milliAmps);

/**
 * @brief 启动图案序列一轮（需先 PreparePatternProjection）。
 */
bool StartPatternSequence(void);

/** Stop and reload the pattern table before retrying a failed burst. */
bool ResetPatternSequence(void);

/**
 * @brief 播放图案序列一轮，投完自动停止。
 */
void PlayOnce(void);

/**
 * @brief 循环播放图案序列，直到调用 StopProjection()。
 */
void PlayContinually(void);

/**
 * @brief 使能 Trigger Out 2（用于相机曝光同步）。
 */
bool EnableTriggerOut2(void);

/**
 * @brief 禁用 Trigger Out 2。
 */
void DisableTriggerOut2(void);

/**
 * @brief 打印 DLP 控制器设备信息（设备 ID、连接状态、当前操作模式）。
 */
void PrintDeviceInfo(void);
/** Read-only timing probe; initializes and acquires the bus, then releases it. */
bool DiagnoseDlpReads(void);

/** Select a verified read transaction timing on an already acquired I2C bus.
 * Only reads controller ID, operating mode and LED registers; no projection,
 * trigger or LED writes. On failure restores the previous timing.
 */
typedef void (*DlpReadProbeLog)(const char* message, void* context);
bool ConfigureDlpReadTiming(DlpReadProbeLog log, void* context);

/** LED 电流快照，数值为 IDAC 控制值，不是 mA。valid=false 时不可使用。 */
typedef struct DlpLedCurrentReading {
    uint16_t red;
    uint16_t green;
    uint16_t blue;
    bool valid;
} DlpLedCurrentReading;

/**
 * @brief 回读并打印 RGB 电流；失败打印错误码并返回无效快照。
 * 调用前须初始化通信并取得 I2C 总线。stage 可为空。
 * 不修改投影设置。读取原始电流须在 StopProjection 清零前进行。
 */
DlpLedCurrentReading ReadLedCurrent(const char* stage);

/** 打印两次有效回读的差值；任一次失败时不进行数值比较。 */
void PrintLedCurrentComparison(DlpLedCurrentReading before,
                               DlpLedCurrentReading after);

#ifdef __cplusplus
}
#endif

#endif /* DLP_CONTROL_H */
