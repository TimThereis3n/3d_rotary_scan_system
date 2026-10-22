/**
 * @file    rotate_one_second.cpp
 * @brief   Run the bottom continuous-rotation servo for one second.
 *
 * The bottom axis receives a signed speed command. The top arm receives and
 * holds an absolute angle command in the same frame.
 *
 * Edit the constants below before building to select the serial port,
 * target speed, calibrated arm PWM, and wait interval.
 */

#include "platform.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

namespace {

constexpr char kSerialPort[] = "COM3";
constexpr int kTiltPwm = TILT_HOME_PWM;

// constexpr int kPanSpeed = -100;
// constexpr int kWaitMs = 3000;

constexpr int kPanSpeed = 50;
constexpr int kWaitMs = 240;

//-100 3000 反向转370°左右
//50 240 正向转10°左右

//75 360 正向大概每次40°    9/T

//75 400 正向大概每次45°    8/T

//75 540 正向大概每次60°    6/T
//-75 640 反向大概每次60°

} // namespace

int main()
{
    if (kPanSpeed < PAN_SPEED_MIN || kPanSpeed > PAN_SPEED_MAX ||
        kTiltPwm < 250 || kTiltPwm > 1250 || kWaitMs < 0) {
        std::cerr << "Invalid constants in rotate_one_second.cpp\n";
        return 2;
    }

    PlatformCtrl platform;
    if (!platform.init(kSerialPort, 115200, false)) {
        std::cerr << "Failed to open platform port: " << kSerialPort << '\n';
        return 1;
    }

    std::cout << "Connected to " << kSerialPort << '\n'
              << "Running pan at speed " << kPanSpeed
              << " for " << kWaitMs << " ms, tilt PWM = " << kTiltPwm << ".\n";

    // Hold the calibrated 135-degree mechanical arm position before moving the bottom axis.
    platform.stopPan(kTiltPwm);
    std::this_thread::sleep_for(std::chrono::milliseconds(800));

    const auto start = std::chrono::steady_clock::now();
    platform.setPanSpeedPwm(kPanSpeed, kTiltPwm);
    std::this_thread::sleep_for(std::chrono::milliseconds(kWaitMs));

    // Zero speed stops the bottom servo while preserving the top angle.
    // Repeat the stop frame briefly so USB-UART buffering cannot lose the final command.
    for (int i = 0; i < 6; ++i) {
        platform.stopPan(kTiltPwm);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start);

    std::cout << "Command interval complete: " << elapsed.count() << " ms.\n"
              << "Bottom pan stop command sent; tilt remains at " << kTiltPwm
              << " PWM.\n";

    platform.close();
    return 0;
}
