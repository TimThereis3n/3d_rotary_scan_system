/**
 * @file    runBasler.cpp
 * @brief   相机交互式控制台示例
 */

#include "camera.h"
#include <iostream>
#include <string>
#include <thread>
#include <chrono>

void printMenu()
{
    std::cout << "\n========================================" << std::endl;
    std::cout << "  Basler Camera Control Console" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "  [1] Single Shot (grab one image immediately)" << std::endl;
    std::cout << "  [2] Enable Trigger Mode" << std::endl;
    std::cout << "  [3] Stop Trigger Mode" << std::endl;
    std::cout << "  [4] Show Camera Status" << std::endl;
    std::cout << "  [0] Exit" << std::endl;
    std::cout << "========================================" << std::endl;
    std::cout << "Select: ";
}

void printTriggerSourceMenu()
{
    std::cout << "\n--- Select Trigger Source ---" << std::endl;
    std::cout << "  [1] Line1" << std::endl;
    std::cout << "  [2] Line2" << std::endl;
    std::cout << "  [3] Line3 (default)" << std::endl;
    std::cout << "  [4] Line4" << std::endl;
    std::cout << "  [5] Software" << std::endl;
    std::cout << "Select: ";
}

int main()
{
    std::cout << "========================================" << std::endl;
    std::cout << "Basler Camera Control" << std::endl;
    std::cout << "========================================" << std::endl;

    CameraParams params;
    params.exposureTimeUs = 600000.0;
    params.gain = 0.0;
    params.imagesPerBatch = 1;
    params.startIndex = 1;
    params.triggerSource = TRIGGER_LINE1;

    BaslerCamera camera;
    if (!camera.init(params)) {
        std::cerr << "[Error] Camera initialization failed!" << std::endl;
        std::system("pause");
        return -1;
    }

    std::cout << "[Info] Camera initialized successfully." << std::endl;
    std::cout << "[Info] Image save path: " << IMAGE_SAVED_PATH << std::endl;

    bool triggerModeActive = false;
    int choice = -1;

    while (true) {
        printMenu();
        std::cin >> choice;
        std::cin.ignore();

        switch (choice) {
            case 1: {
                camera.captureSingleShot("");
                break;
            }

            case 2: {
                if (triggerModeActive) {
                    std::cout << "[Warning] Trigger mode is already active." << std::endl;
                    break;
                }

                // 选择触发源
                int srcChoice;
                printTriggerSourceMenu();
                std::cin >> srcChoice;
                std::cin.ignore();

                TriggerSource selectedSource = TRIGGER_LINE1;
                switch (srcChoice) {
                    case 1: selectedSource = TRIGGER_LINE1; break;
                    case 3: selectedSource = TRIGGER_LINE3; break;
                    case 4: selectedSource = TRIGGER_LINE4; break;
                    case 5: selectedSource = TRIGGER_SOFTWARE; break;
                    default:
                        std::cout << "[Error] Invalid selection, using Line3." << std::endl;
                        selectedSource = TRIGGER_LINE3;
                        break;
                }

                if (!camera.enableTriggerMode(selectedSource)) {
                    std::cout << "[Error] Failed to enable trigger mode." << std::endl;
                    break;
                }

                triggerModeActive = true;
                std::cout << "[Trigger Mode] Each trigger will capture 1 image." << std::endl;
                std::cout << "[Trigger Mode] Type '3' to stop." << std::endl;

                std::thread triggerThread([&camera, &triggerModeActive]() {
                    int imageIndex = 1;
                    while (triggerModeActive) {
                        bool success = camera.captureBatch("", 1);
                        if (success) {
                            std::cout << "[Trigger] Image " << imageIndex++ << " captured." << std::endl;
                        } else {
                            std::cout << "[Trigger] Capture failed or timeout." << std::endl;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    std::cout << "[Trigger Mode] Stopped." << std::endl;
                });
                triggerThread.detach();
                break;
            }

            case 3: {
                if (!triggerModeActive) {
                    std::cout << "[Warning] Trigger mode is not active." << std::endl;
                    break;
                }
                triggerModeActive = false;
                camera.stopTriggerMode();
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                break;
            }

            case 4: {
                std::cout << "\n===== Camera Status =====" << std::endl;
                std::cout << "  Trigger Mode Active : " << (triggerModeActive ? "YES" : "NO") << std::endl;
                std::cout << "  Is Grabbing         : " << (camera.isGrabbing() ? "YES" : "NO") << std::endl;
                std::cout << "  Is Trigger Ready    : " << (camera.isTriggerReady() ? "YES" : "NO") << std::endl;
                std::cout << "  Exposure Time       : " << params.exposureTimeUs << " us" << std::endl;
                std::cout << "  Gain                : " << params.gain << std::endl;
                std::cout << "  Save Path           : " << IMAGE_SAVED_PATH << std::endl;
                std::cout << "========================\n" << std::endl;
                break;
            }

            case 0: {
                std::cout << "[Exit] Shutting down..." << std::endl;
                if (triggerModeActive) {
                    triggerModeActive = false;
                    camera.stopTriggerMode();
                }
                camera.stop();
                std::cout << "[Exit] Done." << std::endl;
                std::system("pause");
                return 0;
            }

            default: {
                std::cout << "[Error] Invalid choice." << std::endl;
                break;
            }
        }
    }

    camera.stop();
    std::system("pause");
    return 0;
}