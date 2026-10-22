#include <pylon/PylonIncludes.h>
#include <pylon/usb/BaslerUsbInstantCamera.h>
#include "camera_parameters.h"
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}

void testDelay() {
    // Real GenApi float nodes with controlled limits/access; no camera needed.
    GenApi::CNodeMapRef nodes;
    nodes._LoadXMLFromString(R"xml(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="DelayTest" VendorName="Test" StandardNameSpace="None"
 SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
 MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
 ProductGuid="00000000-0000-0000-0000-000000000001"
 VersionGuid="00000000-0000-0000-0000-000000000002"
 xmlns="http://www.genicam.org/GenApi/Version_1_0">
 <Float Name="TriggerDelay" NameSpace="Custom"><Value>0</Value><Min>0</Min><Max>1000</Max></Float>
</RegisterDescription>)xml");
    const auto bounded = cameraTriggerDelay(*nodes._Ptr, 10000000, true);
    check(bounded.writable && bounded.maximum == 1000 && bounded.actual == 1000,
          "stale out-of-range delay must be bounded to the camera's real limits");
    check(cameraTriggerDelay(*nodes._Ptr, -1, true).actual == 0, "lower delay bound");
    check(cameraTriggerDelay(*nodes._Ptr, 25, true).actual == 25, "valid delay is preserved");
    check(cameraTriggerDelay(*nodes._Ptr, 900, false).actual == 25,
          "TriggerMode Off readback must not change delay");
    GenApi::CNodeMapRef legacy;
    legacy._LoadXMLFromString(R"xml(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="LegacyTest" VendorName="Test" StandardNameSpace="None"
 SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
 MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
 ProductGuid="00000000-0000-0000-0000-000000000003"
 VersionGuid="00000000-0000-0000-0000-000000000004"
 xmlns="http://www.genicam.org/GenApi/Version_1_0">
 <Float Name="TriggerDelayAbs" NameSpace="Custom"><ImposedAccessMode>RO</ImposedAccessMode><Value>15</Value><Min>0</Min><Max>200</Max></Float>
</RegisterDescription>)xml");
    const auto readonly = cameraTriggerDelay(*legacy._Ptr, 100, true);
    check(readonly.readable && !readonly.writable && readonly.actual == 15,
          "read-only legacy delay is reported without a write or connection failure");
    GenApi::CNodeMapRef missing;
    missing._LoadXMLFromString(R"xml(<?xml version="1.0" encoding="utf-8"?>
<RegisterDescription ModelName="MissingTest" VendorName="Test" StandardNameSpace="None"
 SchemaMajorVersion="1" SchemaMinorVersion="1" SchemaSubMinorVersion="0"
 MajorVersion="1" MinorVersion="0" SubMinorVersion="0"
 ProductGuid="00000000-0000-0000-0000-000000000005"
 VersionGuid="00000000-0000-0000-0000-000000000006"
 xmlns="http://www.genicam.org/GenApi/Version_1_0">
 <Integer Name="Unused" NameSpace="Custom"><Value>0</Value></Integer>
</RegisterDescription>)xml");
    const auto unsupported = cameraTriggerDelay(*missing._Ptr, 500, true);
    check(!unsupported.readable && !unsupported.writable,
          "missing optional delay must not prevent connection");
}

void describeDelay(GenApi::INodeMap& nodes, const char* state) {
    GenApi::CFloatPtr delay(nodes.GetNode("TriggerDelay"));
    std::cout << state << ": readable=" << GenApi::IsReadable(delay)
              << " writable=" << GenApi::IsWritable(delay);
    if (GenApi::IsReadable(delay))
        std::cout << " value=" << delay->GetValue() << " min=" << delay->GetMin()
                  << " max=" << delay->GetMax();
    std::cout << std::endl;
}

// Explicit opt-in hardware diagnostic: never grab frames, execute a trigger,
// change projection or move the platform. Restore the original trigger mode.
void probeCamera() {
    Pylon::CDeviceInfo info;
    info.SetDeviceClass(Pylon::CBaslerUsbInstantCamera::DeviceClass());
    Pylon::CBaslerUsbInstantCamera camera(Pylon::CTlFactory::GetInstance().CreateFirstDevice(info));
    camera.Open();
    auto& nodes = camera.GetNodeMap();
    GenApi::CEnumerationPtr mode(nodes.GetNode("TriggerMode"));
    const auto original = mode->ToString();
    try {
        std::cout << "Model=" << camera.GetDeviceInfo().GetModelName()
                  << " serial=" << camera.GetDeviceInfo().GetSerialNumber()
                  << " TriggerMode=" << original << std::endl;
        describeDelay(nodes, "Original");
        mode->FromString("Off");
        describeDelay(nodes, "TriggerMode=Off");
        mode->FromString("On");
        describeDelay(nodes, "TriggerMode=On");
        mode->FromString(original);
        std::cout << "Original TriggerMode restored; no acquisition performed." << std::endl;
    } catch (...) {
        mode->FromString(original);
        throw;
    }
    camera.Close();
}
} // namespace

int main(int argc, char* argv[]) {
    Pylon::PylonAutoInitTerm pylon;
    try {
        if (argc == 2 && std::string(argv[1]) == "--probe-camera") probeCamera();
        else if (argc == 1) testDelay();
        else throw std::runtime_error("Use --probe-camera for the explicit hardware diagnostic.");
        return 0;
    } catch (const Pylon::GenericException& error) {
        std::cerr << error.GetDescription() << std::endl;
    } catch (const std::exception& error) {
        std::cerr << error.what() << std::endl;
    }
    return 1;
}
