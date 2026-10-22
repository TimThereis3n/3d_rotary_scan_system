// The Cypress transport is replaced here only. No real DLL or device is used.
#include "dlp_control.h"
#include "cypress_i2c.h"
#include "dlpc34xx.h"

#include <cstring>
#include <cmath>
#include <stdexcept>

namespace {
enum class Policy { StopStart, RepeatedStart, FailAll };
Policy policy = Policy::StopStart;
bool stop = true, requestStop = true, wrongId = false, failLed = false;
unsigned opcode = 0, successfulIds = 0, successfulModes = 0, successfulLeds = 0;
void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}
void reset(Policy wanted) {
    policy = wanted;
    wrongId = failLed = false;
    successfulIds = successfulModes = successfulLeds = 0;
}
}

extern "C" {
bool CYPRESS_I2C_ConnectToCyI2C() { return true; }
bool CYPRESS_I2C_RequestI2CBusAccess() { return true; }
bool CYPRESS_I2C_RelinquishI2CBusAccess() { return true; }
const char* CYPRESS_I2C_LastError() { return "mock transport failure"; }
void CYPRESS_I2C_SetStopBit(bool value) { stop = value; }
bool CYPRESS_I2C_WriteI2C(uint32_t length, uint8_t* bytes) {
    check(length == 1, "probe must issue read-command bytes only");
    opcode = bytes[0];
    check(opcode == 0xd4 || opcode == 0x06 || opcode == 0x55,
          "probe must not change projection, LEDs or triggers");
    requestStop = stop;
    return true;
}
bool CYPRESS_I2C_ReadI2C(uint32_t length, uint8_t* bytes) {
    check(stop, "read transaction must end with STOP");
    if (policy == Policy::FailAll ||
        (policy == Policy::StopStart && !requestStop) ||
        (policy == Policy::RepeatedStart && requestStop)) return false;
    std::memset(bytes, 0, length);
    if (opcode == 0xd4) {
        check(length == 1, "controller ID read length");
        bytes[0] = wrongId ? 0x0c : 0x0b;
        ++successfulIds;
    } else if (opcode == 0x06) {
        check(length == 1, "operating mode read length");
        bytes[0] = 2;
        ++successfulModes;
    } else {
        check(length == 6, "LED register read length");
        if (failLed) return false;
        ++successfulLeds;
    }
    return true;
}
}

int main() {
    InitConnectionAndCommandLayer();
    reset(Policy::StopStart);
    check(ConfigureDlpReadTiming(nullptr, nullptr), "original timing must still work");
    check(successfulIds == 2 && successfulModes == 1 && successfulLeds == 1,
          "acceptance requires all readbacks");
    reset(Policy::RepeatedStart);
    check(ConfigureDlpReadTiming(nullptr, nullptr), "fallback to repeated START");
    check(successfulIds == 2 && successfulModes == 1 && successfulLeds == 1,
          "fallback has the same readback requirements");
    DLPC34XX_ControllerDeviceId_e id{};
    check(DLPC34XX_ReadControllerDeviceId(&id) == 0 && id == DLPC34XX_CDI_DLPC3478,
          "chosen timing must persist for subsequent commands");
    reset(Policy::FailAll);
    check(!ConfigureDlpReadTiming(nullptr, nullptr), "no readback must never count as connected");
    reset(Policy::RepeatedStart);
    check(DLPC34XX_ReadControllerDeviceId(&id) == 0, "failed probe restores prior verified timing");
    reset(Policy::StopStart);
    wrongId = true;
    check(!ConfigureDlpReadTiming(nullptr, nullptr), "wrong controller must be rejected");
    reset(Policy::StopStart);
    failLed = true;
    check(!ConfigureDlpReadTiming(nullptr, nullptr), "ID alone must not qualify a timing");
    return 0;
}
