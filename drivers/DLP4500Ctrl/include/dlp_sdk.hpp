/** @file       dlp_sdk.hpp
 *  @brief      Header file that includes all DLP 3D Scanner SDK header files
 *  @copyright  2016 Texas Instruments Incorporated - http://www.ti.com/ ALL RIGHTS RESERVED
 */

/** @mainpage DLP Advanced Light Control Software Development Kit
 *
 * The DLP® Advanced Light Control Software Development Kit (SDK) is a tool designed to enable faster development with
 * DLP technology platforms. The SDK includes pre-built modules that perform specialized tasks using easy
 * to understand methods. The initial goal of the SDK was to create a scaleable platform for 3D machine vision
 * applications, but is not limited to that specific application. The SDK framework is also suitable for 3D printing,
 * spectroscopy, and any other application that requires the use of DLP technology in a simple to use interface.
 *
 *
 * For help, please refer to the <a href="http://e2e.ti.com/support/dlp__mems_micro-electro-mechanical_systems/">DLP and MEMS TI E2E Community Support Forums</a>
 *
 */


#ifndef DLP_STRUCTURED_LIGHT_SDK_HPP
#define DLP_STRUCTURED_LIGHT_SDK_HPP

// Preserve the original SDK umbrella for future expansion.
// The control-only CMake target avoids unrelated OpenCV dependencies.
#ifndef DLP4500_CONTROL_ONLY
// Include SDK headers
#include <common/returncode.hpp>
#include <common/debug.hpp>
#include <common/other.hpp>
#include <common/image/image.hpp>
#include <common/parameters.hpp>
#include <common/capture/capture.hpp>
#include <common/pattern/pattern.hpp>
#include <common/point_cloud/point_cloud.hpp>
#include <common/module.hpp>

#include <camera/camera.hpp>
#include <camera/opencv_cam/opencv_cam.hpp>
#include <camera/pg_flycap2/pg_flycap2_c.hpp>

#include <structured_light/structured_light.hpp>
#include <structured_light/gray_code/gray_code.hpp>
#include <structured_light/three_phase/three_phase.hpp>

#include <dlp_platforms/dlp_platform.hpp>
#include <dlp_platforms/lightcrafter_3000/lcr3000.hpp>
#include <dlp_platforms/lightcrafter_4500/lcr4500.hpp>
#include <dlp_platforms/lightcrafter_6500/lcr6500.hpp>

#include <calibration/calibration.hpp>
#include <geometry/geometry.hpp>
#endif // DLP4500_CONTROL_ONLY

/** @defgroup   group_Common Common
 *  @brief      Contains common functions relating to strings, numbers, and time
 */


#include <string>
#include <vector>

// 单设备、单线程接口。不要与直接调用 DLPC350 API 混用（底层有全局状态）。
namespace dlp4500 {
struct PatternEntry {
    unsigned int flashImage = 0; // 已烧录的24位Flash图像索引；本接口不烧录
    int patternNumber = 0;      // 位平面编号，按DLPC350手册选择
    int bitDepth = 1;           // 1..8
    int ledSelect = 1;          // R=1, G=2, B=4，可组合
    bool invert = false;
    bool insertBlack = true;
};
struct SequenceConfig {
    std::vector<PatternEntry> patterns; // 1..128条；最多64个图像切换条目
    unsigned int exposureUs = 10000;
    unsigned int framePeriodUs = 12000;
    unsigned int patternsPerTriggerOut2 = 1; // 仅循环播放使用
};

// 所有bool操作：true成功，false失败；失败原因见GetLastError()。
const std::string& GetLastError();
bool IsConnected();
bool InitConnectionAndCommandLayer();
bool CloseConnection(); // 尽力停止、关灯，再关闭USB

// 使用已有Flash图像构造RAM中的标准固定曝光LUT；不修改Flash。
// 完成后保持停止、关灯；需Prepare校验后才能启动。
bool ConfigureFlashSequence(const SequenceConfig& config);
// 也可使用GUI预先配置的Flash序列，但必须是标准固定曝光trigger mode 1。
// 在相机armed前调用：切换模式、设置单次/循环、校验、恢复LED序列控制，不播放。
bool PreparePatternProjection(bool repeat = false, unsigned int validationTimeoutMs = 5000);
bool StartPatternSequence(); // 只启动，不切模式；必须已成功Prepare
bool PlayOnce();
bool PlayContinually();
bool StopProjection(); // 停序列并禁用LED，保留电流设置和Pattern模式

// 原始PWM值0..255，亮度方向取决于板卡PWM极性；不自动覆盖此设置。
bool SetLedCurrent(unsigned int red, unsigned int green, unsigned int blue);
// DLPC350没有独立的Trigger Out使能开关，不提供伪造的Enable/Disable接口。
// Out1用于逐图案曝光同步；Out2用于序列/分组同步。
// 延迟是寄存器编码而非微秒，0xBB约为零延迟；Out2无下降沿延迟。
// 此操作停止投影并使准备状态失效，之后需重新Prepare。
bool ConfigureTriggerOut(unsigned int output, bool inverted = false,
                         unsigned int risingCode = 0xBB, unsigned int fallingCode = 0xBB);
bool PrintDeviceInfo();
bool PrintSystemStatus();
bool PrintPatternStatus();
bool PrintPatternOrderTable();
bool PrintTriggerConfig();
}

#endif  //#ifndef DLP_STRUCTURED_LIGHT_SDK_HPP



