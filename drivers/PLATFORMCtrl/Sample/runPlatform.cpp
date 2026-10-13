/**
 * @file    runPlatform.cpp
 * @brief   Console demo for the 360-degree pan speed / 180-degree tilt mode.
 */

#include "platform.h"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

int readInteger(const std::string& prompt)
{
    int value = 0;
    for (;;) {
        std::cout << prompt;
        if (std::cin >> value) {
            std::cin.ignore(10000, '\n');
            return value;
        }
        std::cin.clear();
        std::cin.ignore(10000, '\n');
        std::cout << "Invalid number.\n";
    }
}

int readSpeed()
{
    for (;;) {
        const int speed = readInteger("Pan speed (-127..127, 0=stop): ");
        if (speed >= PAN_SPEED_MIN && speed <= PAN_SPEED_MAX) return speed;
        std::cout << "Speed must be between " << PAN_SPEED_MIN << " and "
                  << PAN_SPEED_MAX << ".\n";
    }
}

int readTilt()
{
    for (;;) {
        const int tilt = readInteger("Tilt angle (9..171): ");
        if (isValidAngle(tilt, TILT_MIN, TILT_MAX)) return tilt;
        std::cout << "Tilt must be between " << TILT_MIN << " and "
                  << TILT_MAX << ".\n";
    }
}

void waitForEnter()
{
    std::cout << "Press Enter to continue...";
    std::cin.get();
}

void printMenu()
{
    std::cout << "\n========================================\n"
              << "  360-degree Platform Control\n"
              << "========================================\n"
              << "  [1] Run PAN for a fixed time\n"
              << "  [2] Set TILT angle (PAN stopped)\n"
              << "  [3] Run PAN and hold TILT\n"
              << "  [4] Stop PAN / reset TILT home\n"
              << "  [5] Forward/reverse test\n"
              << "  [6] Change Port\n"
              << "  [0] Exit\n"
              << "========================================\n";
}

} // namespace

int main()
{
    std::vector<std::string> ports = scanSerialPorts();
    std::string selectedPort;
    if (ports.empty()) {
        std::cout << "No serial ports detected.\n";
        std::cout << "Port (for example COM3): ";
        std::cin >> selectedPort;
        std::cin.ignore(10000, '\n');
    } else {
        printPortList(ports);
        const int index = ports.size() > 1
            ? readInteger("Select port index: ") : 0;
        selectedPort = ports[static_cast<size_t>(
            index >= 0 && index < static_cast<int>(ports.size()) ? index : 0)];
    }

    PlatformCtrl platform;
    if (!platform.init(selectedPort, 115200, false)) {
        std::cerr << "Failed to open " << selectedPort << '\n';
        return 1;
    }
    platform.reset();

    for (;;) {
        printMenu();
        const int choice = readInteger("Select: ");
        if (choice == 0) break;

        if (choice == 1 || choice == 3) {
            const int speed = readSpeed();
            const int tilt = choice == 3 ? readTilt() : TILT_CENTER;
            const int duration = readInteger("Run time (ms): ");
            if (duration < 0) {
                std::cout << "Duration must be non-negative.\n";
                continue;
            }
            platform.setPanSpeed(speed, static_cast<uint8_t>(tilt));
            std::this_thread::sleep_for(std::chrono::milliseconds(duration));
            platform.stopPan(TILT_HOME_PWM);
            std::cout << "PAN stopped.\n";
        } else if (choice == 2) {
            const int tilt = readTilt();
            platform.setTiltAngle(static_cast<uint8_t>(tilt));
            std::cout << "TILT set to " << tilt << " degrees.\n";
        } else if (choice == 4) {
            platform.reset();
            std::cout << "PAN stopped; TILT set to home PWM.\n";
        } else if (choice == 5) {
            const int duration = readInteger("Each direction time (ms): ");
            if (duration < 0) continue;
            platform.setPanSpeed(50, TILT_CENTER);
            std::this_thread::sleep_for(std::chrono::milliseconds(duration));
            platform.setPanSpeed(-50, TILT_CENTER);
            std::this_thread::sleep_for(std::chrono::milliseconds(duration));
            platform.stopPan(TILT_HOME_PWM);
            std::cout << "Forward/reverse test complete.\n";
        } else if (choice == 6) {
            platform.close();
            std::cout << "New port (for example COM3): ";
            std::cin >> selectedPort;
            std::cin.ignore(10000, '\n');
            if (!platform.init(selectedPort, 115200, false)) {
                std::cerr << "Failed to open " << selectedPort << '\n';
            } else {
                platform.reset();
            }
        } else {
            std::cout << "Unknown menu item.\n";
        }
        waitForEnter();
    }

    platform.reset();
    platform.close();
    return 0;
}
