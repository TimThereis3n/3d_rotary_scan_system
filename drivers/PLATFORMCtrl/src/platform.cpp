/**
 * @file    platform.cpp
 * @brief   云台控制类实现
 */

#include "platform.h"
#include <iostream>
#include <cstring>
#include <algorithm>
#include <sstream>
#include <chrono>        
#include <thread> 

//=============================================================================
// 角度验证
//=============================================================================

bool isValidAngle(int angle, int minAngle, int maxAngle)
{
    // 舵机角度按整数度发送，允许范围内的每一个整数角度。
    return angle >= minAngle && angle <= maxAngle;
}

//=============================================================================
// 串口扫描
//=============================================================================

std::vector<std::string> scanSerialPorts()
{
    std::vector<std::string> ports;
#ifdef _WIN32
    for (int i = 1; i <= 20; ++i) {
        std::string port = "COM" + std::to_string(i);
        HANDLE h = CreateFileA(
            ("\\\\.\\" + port).c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0, NULL, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, NULL
        );
        if (h != INVALID_HANDLE_VALUE) {
            ports.push_back(port);
            CloseHandle(h);
        }
    }
#else
    for (int i = 0; i < 20; ++i) {
        std::string port = "/dev/ttyACM" + std::to_string(i);
        int fd = open(port.c_str(), O_RDWR | O_NOCTTY | O_NDELAY);
        if (fd >= 0) {
            ports.push_back(port);
            close(fd);
        }
    }
    for (int i = 0; i < 20; ++i) {
        std::string port = "/dev/ttyUSB" + std::to_string(i);
        int fd = open(port.c_str(), O_RDWR | O_NOCTTY | O_NDELAY);
        if (fd >= 0) {
            ports.push_back(port);
            close(fd);
        }
    }
#endif
    return ports;
}

void printPortList(const std::vector<std::string>& ports)
{
    if (ports.empty()) {
        std::cout << "  No serial ports found." << std::endl;
        return;
    }
    for (size_t i = 0; i < ports.size(); ++i) {
        std::cout << "  [" << i << "] " << ports[i] << std::endl;
    }
}

//=============================================================================
// SerialPort 实现 (Windows)
//=============================================================================

#ifdef _WIN32

SerialPort::SerialPort()
    : m_handle(INVALID_HANDLE_VALUE)
    , m_isOpen(false)
{
}

SerialPort::~SerialPort()
{
    close();
}

bool SerialPort::open(const std::string& port, int baudrate)
{
    if (m_isOpen) close();

    std::string fullPort = "\\\\.\\" + port;
    m_handle = CreateFileA(
        fullPort.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );

    if (m_handle == INVALID_HANDLE_VALUE) {
        std::cerr << "[SerialPort] Failed to open " << port << std::endl;
        return false;
    }

    DCB dcb = {0};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(m_handle, &dcb)) {
        std::cerr << "[SerialPort] GetCommState failed" << std::endl;
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
        return false;
    }

    dcb.BaudRate = baudrate;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fRtsControl = RTS_CONTROL_DISABLE;

    if (!SetCommState(m_handle, &dcb)) {
        std::cerr << "[SerialPort] SetCommState failed" << std::endl;
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
        return false;
    }

    COMMTIMEOUTS timeouts = {0};
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = 50;
    timeouts.ReadTotalTimeoutMultiplier = 10;
    timeouts.WriteTotalTimeoutConstant = 50;
    timeouts.WriteTotalTimeoutMultiplier = 10;

    if (!SetCommTimeouts(m_handle, &timeouts)) {
        std::cerr << "[SerialPort] SetCommTimeouts failed" << std::endl;
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
        return false;
    }

    m_isOpen = true;
    std::cout << "[SerialPort] Opened " << port << " at " << baudrate << " baud" << std::endl;
    return true;
}

void SerialPort::close()
{
    if (m_handle != INVALID_HANDLE_VALUE) {
        // Wait until queued bytes, including the final stop frame, reach the port.
        FlushFileBuffers(m_handle);
        CloseHandle(m_handle);
        m_handle = INVALID_HANDLE_VALUE;
        m_isOpen = false;
    }
}

bool SerialPort::isOpen() const
{
    return m_isOpen;
}

int SerialPort::write(const uint8_t* data, int len)
{
    if (!m_isOpen || m_handle == INVALID_HANDLE_VALUE) return -1;

    DWORD written;
    if (!WriteFile(m_handle, data, len, &written, NULL)) {
        return -1;
    }
    return static_cast<int>(written);
}

int SerialPort::read(uint8_t* buffer, int len, int timeoutMs)
{
    if (!m_isOpen || m_handle == INVALID_HANDLE_VALUE) return -1;

    DWORD bytesRead = 0;
    if (!ReadFile(m_handle, buffer, len, &bytesRead, NULL)) {
        return -1;
    }
    return static_cast<int>(bytesRead);
}

void SerialPort::flush()
{
    if (m_isOpen && m_handle != INVALID_HANDLE_VALUE) {
        PurgeComm(m_handle, PURGE_RXCLEAR | PURGE_TXCLEAR);
    }
}

#else // Linux

#include <fcntl.h>
#include <unistd.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <cerrno>

SerialPort::SerialPort()
    : m_fd(-1)
    , m_isOpen(false)
{
}

SerialPort::~SerialPort()
{
    close();
}

bool SerialPort::open(const std::string& port, int baudrate)
{
    if (m_isOpen) close();

    // Qt enumerates Linux ports as names such as ttyUSB1. Native callers may
    // also supply absolute /dev paths or relative paths to a test device.
    const std::string fullPort = !port.empty() && port.find('/') == std::string::npos
        ? "/dev/" + port : port;
    m_fd = ::open(fullPort.c_str(), O_RDWR | O_NOCTTY | O_NDELAY);
    if (m_fd < 0) {
        const int error = errno;
        std::cerr << "[SerialPort] Failed to open " << fullPort
                  << ": " << std::strerror(error) << " (errno=" << error << ")" << std::endl;
        return false;
    }

    struct termios tty;
    if (tcgetattr(m_fd, &tty) != 0) {
        ::close(m_fd);
        m_fd = -1;
        return false;
    }

    cfsetospeed(&tty, B115200);
    cfsetispeed(&tty, B115200);

    tty.c_cflag &= ~PARENB;
    tty.c_cflag &= ~CSTOPB;
    tty.c_cflag &= ~CSIZE;
    tty.c_cflag |= CS8;
    tty.c_cflag &= ~CRTSCTS;
    tty.c_cflag |= CREAD | CLOCAL;

    tty.c_lflag &= ~ICANON;
    tty.c_lflag &= ~ECHO;
    tty.c_lflag &= ~ECHOE;
    tty.c_lflag &= ~ISIG;
    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    tty.c_iflag &= ~(INLCR | ICRNL | IGNCR);
    tty.c_oflag &= ~OPOST;

    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 10;

    if (tcsetattr(m_fd, TCSANOW, &tty) != 0) {
        ::close(m_fd);
        m_fd = -1;
        return false;
    }

    m_isOpen = true;
    std::cout << "[SerialPort] Opened " << fullPort << " at 115200 baud" << std::endl;
    return true;
}

void SerialPort::close()
{
    if (m_fd >= 0) {
        ::close(m_fd);
        m_fd = -1;
        m_isOpen = false;
    }
}

bool SerialPort::isOpen() const
{
    return m_isOpen;
}

int SerialPort::write(const uint8_t* data, int len)
{
    if (!m_isOpen || m_fd < 0) return -1;
    return static_cast<int>(::write(m_fd, data, len));
}

int SerialPort::read(uint8_t* buffer, int len, int timeoutMs)
{
    if (!m_isOpen || m_fd < 0) return -1;
    return static_cast<int>(::read(m_fd, buffer, len));
}

void SerialPort::flush()
{
    if (m_isOpen && m_fd >= 0) {
        tcflush(m_fd, TCIOFLUSH);
    }
}

#endif

//=============================================================================
// PlatformCtrl 实现
//=============================================================================

PlatformCtrl::PlatformCtrl()
    : m_isConnected(false)
{
}

PlatformCtrl::~PlatformCtrl()
{
    close();
}

bool PlatformCtrl::init(const std::string& port, int baudrate, bool resetOnInit)
{
    if (m_isConnected) {
        m_serial.close();
        m_isConnected = false;
    }

    if (!m_serial.open(port, baudrate)) {
        return false;
    }

    m_serial.flush();
    m_isConnected = true;
    std::cout << "[PlatformCtrl] Initialized on " << port << std::endl;

    if (resetOnInit) reset();
    return true;
}

void PlatformCtrl::close()
{
    m_serial.close();
    m_isConnected = false;
}

bool PlatformCtrl::isConnected() const
{
    return m_isConnected;
}

void PlatformCtrl::setPanSpeed(int speed, uint8_t tilt)
{
    if (speed > PAN_SPEED_MAX) speed = PAN_SPEED_MAX;
    if (speed < PAN_SPEED_MIN) speed = PAN_SPEED_MIN;

    // The HAL firmware interprets the pan byte as a signed int8 speed.
    const auto speedCode = static_cast<uint8_t>(static_cast<int8_t>(speed));
    sendFrame(speedCode, tilt);
}

void PlatformCtrl::setPanSpeedPwm(int speed, int tiltPwm)
{
    if (tiltPwm < 250) tiltPwm = 250;
    if (tiltPwm > 1250) tiltPwm = 1250;

    // The firmware's current USART mapping is PWM = 250 + angle * 1000 / 180.
    const auto tiltCommand = static_cast<uint8_t>(std::lround(
        (tiltPwm - 250.0) * 180.0 / 1000.0));
    setPanSpeed(speed, tiltCommand);
}

void PlatformCtrl::stopPan(int tiltPwm)
{
    setPanSpeedPwm(PAN_STOP_SPEED, tiltPwm);
}

void PlatformCtrl::setTiltAngle(uint8_t angle)
{
    // A zero PAN speed is the stop command in the 360-degree firmware.
    sendFrame(PAN_STOP_SPEED, angle);
}

void PlatformCtrl::reset()
{
    stopPan(TILT_HOME_PWM);
}

//=============================================================================
// 发送帧（直接计算校验码）
//=============================================================================

void PlatformCtrl::sendFrame(uint8_t pan, uint8_t tilt)
{
    if (!m_isConnected) {
        std::cerr << "[PlatformCtrl] Not connected!" << std::endl;
        return;
    }

    uint8_t frame[10] = {0};
    frame[0] = 0xFF;
    frame[1] = 0xFE;
    frame[2] = pan;
    frame[3] = tilt;
    frame[9] = pan ^ tilt;

    // 调试打印
    printf("[sendFrame] ");
    for (int i = 0; i < 10; ++i) {
        printf("%02X ", frame[i]);
    }
    printf("\n");

    m_serial.write(frame, 10);
}

//=============================================================================
// 解析反馈数据
//=============================================================================

bool PlatformCtrl::parseFeedback(const std::string& raw, int& panAngle, int& tiltAngle)
{
    int pan = -1, tilt = -1;

    // 找 A 后面的数字
    size_t posA = raw.find('A');
    if (posA != std::string::npos) {
        for (size_t i = posA + 1; i < raw.length(); ++i) {
            if (raw[i] >= '0' && raw[i] <= '9') {
                std::string num;
                while (i < raw.length() && raw[i] >= '0' && raw[i] <= '9') {
                    num += raw[i++];
                }
                pan = std::stoi(num);
                break;
            }
        }
    }

    // 找 B 后面的数字
    size_t posB = raw.find('B');
    if (posB != std::string::npos) {
        for (size_t i = posB + 1; i < raw.length(); ++i) {
            if (raw[i] >= '0' && raw[i] <= '9') {
                std::string num;
                while (i < raw.length() && raw[i] >= '0' && raw[i] <= '9') {
                    num += raw[i++];
                }
                tilt = std::stoi(num);
                break;
            }
        }
    }

    if (pan != -1 && tilt != -1) {
        panAngle = pan;
        tiltAngle = tilt;
        return true;
    }

    return false;
}

std::string PlatformCtrl::readRawData()
{
    if (!m_isConnected) {
        return "";
    }

    uint8_t buffer[256];
    int bytesRead = m_serial.read(buffer, sizeof(buffer) - 1, 100);

    if (bytesRead > 0) {
        buffer[bytesRead] = '\0';
        return std::string(reinterpret_cast<char*>(buffer), bytesRead);
    }

    return "";
}

bool PlatformCtrl::readFeedback(int& panAngle, int& tiltAngle, int timeoutMs)
{
    if (!m_isConnected) return false;

    std::string allData;
    auto start = std::chrono::steady_clock::now();

    while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(timeoutMs)) {
        uint8_t buffer[64];
        int bytesRead = m_serial.read(buffer, sizeof(buffer) - 1, 20);
        if (bytesRead > 0) {
            allData.append(reinterpret_cast<char*>(buffer), bytesRead);
            int pan = -1, tilt = -1;
            if (parseFeedback(allData, pan, tilt)) {
                panAngle = pan;
                tiltAngle = tilt;
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    return false;
}
