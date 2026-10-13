#include "platform.h"

bool GCD040101M::SendRaw(const std::vector<uint8_t>& frame)
{
    DWORD written = 0;
    bool ok = WriteFile(hSerial, frame.data(), 10, &written, NULL) && written == 10;
    return ok;
}

bool GCD040101M::Open(const std::string& port)
{
    hSerial = CreateFileA(port.c_str(), GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (hSerial == INVALID_HANDLE_VALUE)
        return false;

    DCB dcb = { 0 };
    dcb.DCBlength = sizeof(dcb);
    GetCommState(hSerial, &dcb);
    dcb.BaudRate = CBR_9600;   // baud rate: 9600
    dcb.ByteSize = 8;          // data bits: 8
    dcb.Parity = NOPARITY;     // parity: none
    dcb.StopBits = ONESTOPBIT; // stop bits: 1
    SetCommState(hSerial, &dcb);

    COMMTIMEOUTS to = { 50, 50, 10, 50, 10 };
    SetCommTimeouts(hSerial, &to);

    std::cout << "===== Port opened =====" << std::endl;
    return true;
}

void GCD040101M::Close()
{
    if (hSerial != INVALID_HANDLE_VALUE)
        CloseHandle(hSerial);
}

bool GCD040101M::Move(uint8_t deviceID, uint16_t speed, uint16_t distance, bool direction)
{
    // Each frame is 10 bytes: {0x00, 0x00, 0x40, deviceID, CMD, 0x00, b6, b7, b8, b9}
    //   'P' (distance): parameter byte at index 7, actual stroke = distance * 20 * 0.065 (mm)
    //   'S' (speed)   : parameter byte at index 6
    //   'D' (direction): 0x01 = forward, 0x00 = reverse (byte at index 6)
    //   'G' (go)      : start moving
    std::vector<uint8_t> frames[4] = {
        {0x00, 0x00, 0x40, deviceID, 'P', 0x00, 0x00, static_cast<uint8_t>(distance), 0x00, 0x00},
        {0x00, 0x00, 0x40, deviceID, 'S', 0x00, static_cast<uint8_t>(speed), 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x40, deviceID, 'D', 0x00, static_cast<uint8_t>(direction ? 0x01 : 0x00), 0x00, 0x00, 0x00},
        {0x00, 0x00, 0x40, deviceID, 'G', 0x00, 0x00, 0x00, 0x00, 0x00} };
    for (const auto& f : frames)
    {
        if (!SendRaw(f))
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return true;
}

// Backward-compatible overload: keep the previous default distance (0x14).
bool GCD040101M::Move(uint8_t deviceID, uint16_t speed, bool direction)
{
    return Move(deviceID, speed, 0x14, direction);
}
