/**
 * @file    test_angles.cpp
 * @brief   Validate the 180-degree tilt range and exercise 360-degree pan speed.
 *
 * The 360-degree pan servo has no absolute angle feedback. It must not be
 * tested by sweeping angle values; this sample only tests the valid tilt
 * positions and sends short forward/reverse pan speed commands.
 */

#include "platform.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char* argv[])
{
    const std::string port = argc > 1 ? argv[1] : "COM3";
    PlatformCtrl platform;
    if (!platform.init(port, 115200, false)) {
        std::cerr << "[Error] Failed to open " << port << '\n';
        return 1;
    }

    std::cout << "[Info] 360-degree PAN uses speed commands "
              << PAN_SPEED_MIN << ".." << PAN_SPEED_MAX << ".\n"
              << "[Info] TILT range: " << TILT_MIN << ".." << TILT_MAX
              << " degrees.\n";

    platform.reset();
    std::cout << "[Test] Forward PAN speed...\n";
    platform.setPanSpeed(50, TILT_CENTER);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    platform.stopPan(TILT_HOME_PWM);

    std::cout << "[Test] Reverse PAN speed...\n";
    platform.setPanSpeed(-50, TILT_CENTER);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    platform.stopPan(TILT_HOME_PWM);

    std::cout << "[Test] TILT endpoints...\n";
    platform.setTiltAngle(static_cast<uint8_t>(TILT_MIN));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    platform.setTiltAngle(static_cast<uint8_t>(TILT_MAX));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    platform.reset();

    std::cout << "[Done] Speed and tilt command test complete.\n";
    platform.close();
    return 0;
}
