/**
 * @file    platform.h
 * @brief   云台控制模块 (WHEELTEC 舵机控制板)
 */

#pragma once

#include <string>
#include <cstdint>
#include <cmath>
#include <vector>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
    #include <fcntl.h>
    #include <termios.h>
#endif

//=============================================================================
// 360-degree pan speed and tilt angle constants
//=============================================================================
// The 360-degree firmware does not have a pan angle position loop. The first
// byte of a USART frame is a signed continuous-rotation speed command.
// USART carries A as a signed 8-bit value. Keep one code unused at the
// negative endpoint so conversion is unambiguous on every compiler.
constexpr int PAN_SPEED_MIN = -127;
constexpr int PAN_SPEED_MAX = 127;
constexpr int PAN_STOP_SPEED = 0;

constexpr int TILT_MIN = 9;
constexpr int TILT_MAX = 171;
constexpr int TILT_CENTER = 135;
// Calibrated mechanical home: the current arm is at 135 degrees with PWM 750.
constexpr int TILT_HOME_PWM = 750;

//=============================================================================
// 角度验证函数
//=============================================================================
bool isValidAngle(int angle, int minAngle, int maxAngle);

//=============================================================================
// 串口通信层
//=============================================================================

class SerialPort
{
public:
    SerialPort();
    ~SerialPort();

    bool open(const std::string& port, int baudrate = 115200);
    void close();
    bool isOpen() const;

    int write(const uint8_t* data, int len);
    int read(uint8_t* buffer, int len, int timeoutMs = 100);
    void flush();

private:
#ifdef _WIN32
    HANDLE m_handle;
#else
    int m_fd;
#endif
    bool m_isOpen;
};

//=============================================================================
// 云台控制类
//=============================================================================

class PlatformCtrl
{
public:
    PlatformCtrl();
    ~PlatformCtrl();

    bool init(const std::string& port, int baudrate = 115200,
              bool resetOnInit = true);
    void close();
    bool isConnected() const;

    // Send signed continuous-rotation speed (-127..127) and hold the tilt angle.
    void setPanSpeed(int speed, uint8_t tilt = TILT_CENTER);
    // Send signed pan speed while holding a calibrated arm PWM value.
    void setPanSpeedPwm(int speed, int tiltPwm);
    // Stop the pan servo while holding the requested tilt PWM.
    void stopPan(int tiltPwm = TILT_HOME_PWM);
    void setTiltAngle(uint8_t angle);
    // Stop PAN and move the 180-degree tilt arm to its calibrated home.
    void reset();

    // 读取反馈
    bool readFeedback(int& panAngle, int& tiltAngle, int timeoutMs = 500);
    std::string readRawData();

private:
    SerialPort m_serial;
    bool m_isConnected;

    void sendFrame(uint8_t pan, uint8_t tilt);
    uint8_t calcBCC(const uint8_t* data, int len);
    bool parseFeedback(const std::string& raw, int& panAngle, int& tiltAngle);
};

//=============================================================================
// 辅助函数
//=============================================================================
std::vector<std::string> scanSerialPorts();
void printPortList(const std::vector<std::string>& ports);
