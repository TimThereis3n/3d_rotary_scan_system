#pragma once

#include <pylon/PylonIncludes.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

struct CameraTriggerDelay {
    bool readable = false;
    bool writable = false;
    double minimum = 0, maximum = 0, actual = 0;
};

// Call after selecting FrameStart, the source and the requested TriggerMode.
// Access rights and limits may depend on those nodes. Unsupported/read-only
// delay must not prevent connecting the rest of the camera.
inline CameraTriggerDelay cameraTriggerDelay(GenApi::INodeMap& nodes,
                                             double requested, bool write) {
    if (!std::isfinite(requested)) throw std::runtime_error("TriggerDelay must be finite.");
    GenApi::CFloatPtr delay(nodes.GetNode("TriggerDelay"));
    if (!GenApi::IsReadable(delay)) delay = nodes.GetNode("TriggerDelayAbs");
    CameraTriggerDelay result;
    if (!GenApi::IsReadable(delay)) return result;
    result.readable = true;
    result.minimum = delay->GetMin();
    result.maximum = delay->GetMax();
    result.writable = GenApi::IsWritable(delay);
    if (write && result.writable)
        delay->SetValue(std::clamp(requested, result.minimum, result.maximum));
    result.actual = delay->GetValue();
    return result;
}
