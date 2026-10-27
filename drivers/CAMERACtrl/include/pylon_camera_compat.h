#pragma once

#include <pylon/PylonIncludes.h>

#ifdef _WIN32
#include <pylon/usb/BaslerUsbInstantCamera.h>
namespace pylon_compat {
namespace CameraParams = Basler_UsbCameraParams;
using InstantCamera = Pylon::CBaslerUsbInstantCamera;
using GrabResultPtr = Pylon::CGrabResultPtr;

inline Pylon::String_t usbDeviceClass() {
    return InstantCamera::DeviceClass();
}
}
#else
#include <pylon/BaslerUniversalInstantCamera.h>
namespace pylon_compat {
namespace CameraParams = Basler_UniversalCameraParams;
using InstantCamera = Pylon::CBaslerUniversalInstantCamera;
using GrabResultPtr = Pylon::CBaslerUniversalGrabResultPtr;

inline Pylon::String_t usbDeviceClass() {
    return "BaslerUsb";
}
}
#endif
