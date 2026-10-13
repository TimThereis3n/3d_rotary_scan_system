#include "dlp_sdk.hpp"
#include "dlp_platforms/lightcrafter_4500/common.hpp"
#include "dlp_platforms/lightcrafter_4500/dlpc350_api.hpp"
#include "dlp_platforms/lightcrafter_4500/dlpc350_usb.hpp"
#include <chrono>
#include <cstdio>
#include <thread>

namespace dlp4500 {
namespace {
bool initialized = false;
bool prepared = false;
unsigned int triggerInterval = 1;
std::string error;
bool Fail(const std::string& text) { error = text; return false; }
bool Check(int result, const char* operation) {
    return result >= 0 || Fail(std::string(operation) + " failed");
}
bool Begin() {
    error.clear();
    return IsConnected() || Fail("DLP4500 USB is not connected");
}
bool Abort() {
    prepared = false;
    if (IsConnected()) {
        DLPC350_PatternDisplay(0);
        if (IsConnected()) DLPC350_SetLedEnables(false, false, false, false);
    }
    return false; // Preserve original error.
}
bool StandardConfig(unsigned int& entries, bool& repeat,
                    unsigned int& count, unsigned int& images) {
    int mode = 0;
    bool external = true;
    if (!Check(DLPC350_GetPatternTriggerMode(&mode), "Read trigger mode") ||
        !Check(DLPC350_GetPatternDisplayMode(&external), "Read source")) return false;
    if (mode != 1 || external)
        return Fail("Expected Flash source and fixed-exposure trigger mode 1; configure a sequence first");
    if (!Check(DLPC350_GetPatternConfig(&entries, &repeat, &count, &images), "Read pattern config")) return false;
    return (entries >= 1 && entries <= 128 && images >= 1 && images <= 64) ||
           Fail("Invalid standard LUT size");
}
}

const std::string& GetLastError() { return error; }
bool IsConnected() { return initialized && DLPC350_USB_IsConnected() != 0; }

bool InitConnectionAndCommandLayer() {
    error.clear();
    if (IsConnected()) return true;
    if (!initialized) {
        if (!Check(DLPC350_USB_Init(), "Initialize HIDAPI")) return false;
        initialized = true;
    }
    prepared = false;
    if (!Check(DLPC350_USB_Open(), "Open DLP4500 USB (VID 0451 PID 6401)")) {
        DLPC350_USB_Exit();
        initialized = false;
        return false;
    }
    return true;
}

bool StopProjection() {
    prepared = false;
    if (!Begin()) return false;
    const int stop = DLPC350_PatternDisplay(0);
    // Even if stop fails, attempt LED disable. Do not assume PWM polarity.
    // The vendor transport closes its handle on I/O failure. Do not reuse it.
    const int leds = IsConnected() ? DLPC350_SetLedEnables(false, false, false, false) : -1;
    return Check(stop, "Stop sequence") && Check(leds, "Disable LEDs");
}

bool CloseConnection() {
    error.clear();
    bool ok = true;
    if (IsConnected()) ok = StopProjection();
    prepared = false;
    if (initialized) {
        // Avoid double-close if the vendor transport already closed on failure.
        const int closeResult = IsConnected() ? DLPC350_USB_Close() : 0;
        const int exitResult = DLPC350_USB_Exit();
        initialized = false;
        if (ok) ok = Check(closeResult, "Close USB") && Check(exitResult, "Exit HIDAPI");
    }
    return ok;
}

bool ConfigureFlashSequence(const SequenceConfig& config) {
    if (!Begin()) return false;
    if (config.patterns.empty() || config.patterns.size() > 128)
        return Fail("Pattern count must be 1..128");
    if (!config.exposureUs || config.framePeriodUs < config.exposureUs ||
        (config.framePeriodUs != config.exposureUs && config.framePeriodUs - config.exposureUs < 230))
        return Fail("Frame period must equal exposure or exceed it by at least 230 us");
    if (!config.patternsPerTriggerOut2 || config.patternsPerTriggerOut2 > 256)
        return Fail("Trigger Out2 interval must be 1..256");

    unsigned int flashCount = 0;
    if (!Check(DLPC350_GetNumImagesInFlash(&flashCount), "Read Flash image count")) return false;
    std::vector<unsigned char> images;
    for (std::size_t i = 0; i < config.patterns.size(); ++i) {
        const PatternEntry& p = config.patterns[i];
        if (p.flashImage >= flashCount || p.flashImage > 255 || p.bitDepth < 1 || p.bitDepth > 8 ||
            p.patternNumber < 0 || p.patternNumber > 24 || p.ledSelect < 0 || p.ledSelect > 7)
            return Fail("Invalid Flash image / pattern number / bit depth / LED selection");
        if (p.insertBlack && config.framePeriodUs - config.exposureUs < 230)
            return Fail("Black insertion requires at least 230 us of dark time");
        if (i == 0 || p.flashImage != config.patterns[i - 1].flashImage)
            images.push_back(static_cast<unsigned char>(p.flashImage));
    }
    if (images.size() > 64) return Fail("Image LUT exceeds 64 entries");
    if (!StopProjection()) return false;
    if (!Check(DLPC350_SetPowerMode(false), "Wake controller") ||
        !Check(DLPC350_SetMode(true), "Select pattern mode")) return Abort();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (!Check(DLPC350_SetPatternDisplayMode(false), "Select Flash source") ||
        !Check(DLPC350_SetPatternTriggerMode(1), "Select trigger mode") ||
        !Check(DLPC350_ClearPatLut(), "Clear local LUT")) return Abort();
    for (std::size_t i = 0; i < config.patterns.size(); ++i) {
        const PatternEntry& p = config.patterns[i];
        const bool swap = i == 0 || p.flashImage != config.patterns[i - 1].flashImage;
        if (!Check(DLPC350_AddToPatLut(0, p.patternNumber, p.bitDepth, p.ledSelect,
                   p.invert, p.insertBlack, swap, false), "Add pattern LUT entry")) return Abort();
    }
    if (!Check(DLPC350_SendImageLut(images.data(), static_cast<unsigned int>(images.size())), "Send image LUT") ||
        !Check(DLPC350_SendPatLut(), "Send pattern LUT") ||
        !Check(DLPC350_SetExposure_FramePeriod(config.exposureUs, config.framePeriodUs), "Set exposure / period") ||
        !Check(DLPC350_SetPatternConfig(static_cast<unsigned int>(config.patterns.size()), false,
               static_cast<unsigned int>(config.patterns.size()), static_cast<unsigned int>(images.size())), "Set sequence config"))
        return Abort();
    triggerInterval = config.patternsPerTriggerOut2;
    return true;
}

bool PreparePatternProjection(bool repeat, unsigned int timeoutMs) {
    if (!StopProjection()) return false;
    if (!timeoutMs) return Fail("Validation timeout must be positive");
    if (!Check(DLPC350_SetPowerMode(false), "Wake controller") ||
        !Check(DLPC350_SetMode(true), "Select pattern mode")) return Abort();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    unsigned int entries = 0, count = 0, images = 0;
    bool previousRepeat = false;
    if (!StandardConfig(entries, previousRepeat, count, images)) return Abort();
    // In one-shot mode the third parameter is TOTAL patterns, not Out2 interval.
    if (!Check(DLPC350_SetPatternConfig(entries, repeat, repeat ? triggerInterval : entries, images), "Set playback mode") ||
        !Check(DLPC350_StartPatLutValidate(), "Start LUT validation")) return Abort();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    do {
        bool ready = false;
        unsigned int status = 0;
        if (!Check(DLPC350_CheckPatLutValidate(&ready, &status), "Read LUT validation")) return Abort();
        if (ready) {
            // Reject warnings too: overlapping triggers can corrupt scan synchronization.
            if (status & 0x1F) {
                char message[180];
                std::snprintf(message, sizeof(message),
                    "LUT validation 0x%02X (bits: 0=timing, 1=pattern, 2=Out1, 3=post-sector, 4=dark time)", status);
                Fail(message);
                return Abort();
            }
            if (!Check(DLPC350_SetLedEnables(true, false, false, false), "Enable sequencer LEDs")) return Abort();
            prepared = true;
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (std::chrono::steady_clock::now() < deadline);
    Fail("LUT validation timed out");
    return Abort();
}

bool StartPatternSequence() {
    if (!Begin()) return false;
    if (!prepared) return Fail("Call PreparePatternProjection successfully before StartPatternSequence");
    if (!Check(DLPC350_PatternDisplay(2), "Start sequence")) return Abort();
    return true;
}
bool PlayOnce() { return PreparePatternProjection(false) && StartPatternSequence(); }
bool PlayContinually() { return PreparePatternProjection(true) && StartPatternSequence(); }

bool SetLedCurrent(unsigned int red, unsigned int green, unsigned int blue) {
    if (!Begin()) return false;
    if (red > 255 || green > 255 || blue > 255) return Fail("LED PWM values must be 0..255");
    return Check(DLPC350_SetLedCurrents(static_cast<unsigned char>(red), static_cast<unsigned char>(green),
                                      static_cast<unsigned char>(blue)), "Set LED currents");
}
bool ConfigureTriggerOut(unsigned int output, bool inverted, unsigned int rising, unsigned int falling) {
    if (!Begin()) return false;
    if ((output != 1 && output != 2) || rising > 255 || falling > 255)
        return Fail("Trigger output must be 1/2; delay codes must be 0..255");
    if (!StopProjection()) return false;
    return Check(DLPC350_SetTrigOutConfig(output, inverted, rising, output == 2 ? 0 : falling), "Configure trigger output");
}

bool PrintDeviceInfo() {
    if (!Begin()) return false;
    unsigned int app = 0, api = 0, sw = 0, seq = 0, images = 0;
    bool mode = false, standby = false;
    if (!Check(DLPC350_GetVersion(&app, &api, &sw, &seq), "Read version") ||
        !Check(DLPC350_GetMode(&mode), "Read mode") ||
        !Check(DLPC350_GetPowerMode(&standby), "Read power mode") ||
        !Check(DLPC350_GetNumImagesInFlash(&images), "Read Flash image count")) return false;
    std::printf("DLP4500 USB connected; firmware=0x%08X API=0x%08X SW=0x%08X sequence=0x%08X\nMode=%s standby=%d Flash images=%u\n",
                app, api, sw, seq, mode ? "Pattern" : "Video", standby, images);
    return true;
}
bool PrintSystemStatus() {
    if (!Begin()) return false;
    unsigned char hw = 0, sys = 0, main = 0, r = 0, g = 0, b = 0;
    bool seq = false, re = false, ge = false, be = false, inverted = false;
    if (!Check(DLPC350_GetStatus(&hw, &sys, &main), "Read status") ||
        !Check(DLPC350_GetLedCurrents(&r, &g, &b), "Read LED currents") ||
        !Check(DLPC350_GetLedEnables(&seq, &re, &ge, &be), "Read LED enables") ||
        !Check(DLPC350_GetLEDPWMInvert(&inverted), "Read LED PWM polarity")) return false;
    std::printf("Status HW=0x%02X SYS=0x%02X MAIN=0x%02X\nLED PWM R/G/B=%u/%u/%u inverted=%d; sequencer=%d manual enables=%d/%d/%d\n",
                hw, sys, main, r, g, b, inverted, seq, re, ge, be);
    return true;
}
bool PrintPatternStatus() {
    if (!Begin()) return false;
    unsigned int entries = 0, count = 0, images = 0, action = 0, exposure = 0, period = 0;
    bool repeat = false;
    if (!StandardConfig(entries, repeat, count, images) ||
        !Check(DLPC350_GetPatternDisplay(&action), "Read playback status") ||
        !Check(DLPC350_GetExposure_FramePeriod(&exposure, &period), "Read exposure / period")) return false;
    std::printf("Action=%u (0=stop,1=pause,2=start) prepared=%d repeat=%d\nLUT entries=%u images=%u count/Out2 interval=%u exposure=%u us period=%u us\n",
                action, prepared, repeat, entries, images, count, exposure, period);
    return true;
}
bool PrintPatternOrderTable() {
    if (!Begin()) return false;
    unsigned int entries = 0, count = 0, images = 0;
    bool repeat = false;
    if (!StandardConfig(entries, repeat, count, images) ||
        !Check(DLPC350_GetPatLut(static_cast<int>(entries)), "Read pattern LUT")) return false;
    for (unsigned int i = 0; i < entries; ++i) {
        int trigger = 0, pattern = 0, depth = 0, led = 0;
        bool invert = false, black = false, swap = false, share = false;
        if (!Check(DLPC350_GetPatLutItem(i, &trigger, &pattern, &depth, &led, &invert, &black, &swap, &share), "Read LUT entry")) return false;
        std::printf("[%u] trigger=%d pattern=%d depth=%d LED=%d invert=%d black=%d swap=%d shareOut1=%d\n",
                    i, trigger, pattern, depth, led, invert, black, swap, share);
    }
    unsigned char imageLut[64] = {};
    if (!Check(DLPC350_GetImageLut(imageLut, static_cast<int>(images)), "Read image LUT")) return false;
    std::printf("Image LUT (device readback order):");
    for (unsigned int i = 0; i < images; ++i) std::printf(" %u", imageLut[i]);
    std::printf("\n");
    return true;
}
bool PrintTriggerConfig() {
    if (!Begin()) return false;
    for (unsigned int output = 1; output <= 2; ++output) {
        bool inverted = false;
        unsigned int rising = 0, falling = 0;
        if (!Check(DLPC350_GetTrigOutConfig(output, &inverted, &rising, &falling), "Read trigger output")) return false;
        std::printf("Out%u inverted=%d risingCode=%u", output, inverted, rising);
        if (output == 1) std::printf(" fallingCode=%u", falling);
        std::printf("\n");
    }
    return true;
}
}
