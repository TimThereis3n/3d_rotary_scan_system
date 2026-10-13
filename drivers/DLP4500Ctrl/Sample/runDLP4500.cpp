// DLP4500 interactive control sample. Uses only the public wrapper API.
#include "dlp_sdk.hpp"
#include <iostream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
// Line-based input prevents a bad token from poisoning subsequent menu reads.
// Blank accepts the displayed default; q cancels an operation; EOF exits.
bool ReadNumber(const std::string& prompt, unsigned int minimum,
                unsigned int maximum, unsigned int defaultValue, unsigned int& value) {
    for (;;) {
        std::cout << prompt << " [" << minimum << ".." << maximum
                  << ", 默认 " << defaultValue << "; q取消]: " << std::flush;
        std::string line;
        if (!std::getline(std::cin, line)) return false;
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) { value = defaultValue; return true; }
        line = line.substr(first, line.find_last_not_of(" \t\r") - first + 1);
        if (line == "q" || line == "Q") return false;
        try {
            std::size_t end = 0;
            // Decimal by default, but register codes may also use 0xBB notation.
            const int base = line.size() > 2 && line[0] == '0' &&
                             (line[1] == 'x' || line[1] == 'X') ? 16 : 10;
            const long long parsed = std::stoll(line, &end, base);
            if (end == line.size() && parsed >= minimum && parsed <= maximum) {
                value = static_cast<unsigned int>(parsed);
                return true;
            }
        } catch (...) { }
        std::cout << "输入无效，请输入范围内的整数。\n";
    }
}

void Report(bool ok) {
    if (ok) std::cout << "[成功] 操作完成。\n";
    else std::cout << "[失败] " << dlp4500::GetLastError() << "\n";
}

void ConfigureSequence() {
    dlp4500::SequenceConfig config;
    unsigned int count = 1, exposure = 10000, period = 12000, interval = 1;
    std::cout << "\n使用设备已有的Flash图像配置播放顺序，不上传图片、不烧录Flash。\n"
                 "请先查看设备信息中的Flash图像数量；索引从0开始。\n"
                 "这里只支持固定曝光、内部触发序列。q可取消，取消前不下发配置。\n";
    if (!ReadNumber("图案数量", 1, 128, count, count) ||
        !ReadNumber("曝光时间(us)", 1, 0xFFFFFFFFu, exposure, exposure) ||
        !ReadNumber("帧周期(us)，需等于曝光或至少多230us", 1, 0xFFFFFFFFu, period, period) ||
        !ReadNumber("循环模式Out2触发间隔(图案数)", 1, 256, interval, interval)) return;
    config.exposureUs = exposure;
    config.framePeriodUs = period;
    config.patternsPerTriggerOut2 = interval;

    for (unsigned int i = 0; i < count; ++i) {
        unsigned int flash = 0, pattern = 0, depth = 1, led = 1, invert = 0;
        unsigned int black = period > exposure && period - exposure >= 230 ? 1 : 0;
        if (!config.patterns.empty()) {
            const auto& previous = config.patterns.back();
            flash = previous.flashImage;
            depth = static_cast<unsigned int>(previous.bitDepth);
            led = static_cast<unsigned int>(previous.ledSelect);
        }
        std::cout << "\n--- 图案 " << i + 1 << "/" << count << " ---\n";
        if (!ReadNumber("Flash图像索引", 0, 255, flash, flash) ||
            !ReadNumber("位平面编号(按DLPC350手册选择)", 0, 24, pattern, pattern) ||
            !ReadNumber("位深", 1, 8, depth, depth) ||
            !ReadNumber("LED掩码: R=1 G=2 B=4，可相加", 0, 7, led, led) ||
            !ReadNumber("图案反相: 0否 1是", 0, 1, invert, invert) ||
            !ReadNumber("插入黑场: 0否 1是", 0, 1, black, black)) return;
        dlp4500::PatternEntry entry;
        entry.flashImage = flash;
        entry.patternNumber = static_cast<int>(pattern);
        entry.bitDepth = static_cast<int>(depth);
        entry.ledSelect = static_cast<int>(led);
        entry.invert = invert != 0;
        entry.insertBlack = black != 0;
        config.patterns.push_back(entry);
    }
    Report(dlp4500::ConfigureFlashSequence(config));
    std::cout << "配置成功后仍需准备/校验，或选择单次/循环播放。\n";
}

void SetLed() {
    unsigned int r = 0, g = 0, b = 0;
    std::cout << "输入原始PWM值；亮度方向取决于板卡PWM极性，可先查看系统状态。\n";
    if (ReadNumber("红光PWM", 0, 255, 0, r) &&
        ReadNumber("绿光PWM", 0, 255, 0, g) &&
        ReadNumber("蓝光PWM", 0, 255, 0, b))
        Report(dlp4500::SetLedCurrent(r, g, b));
}

void SetTrigger() {
    unsigned int output = 1, inverted = 0, rising = 187, falling = 187;
    std::cout << "Out1用于逐图案曝光同步；Out2用于序列/分组同步。\n"
                 "延迟填写寄存器编码，187(0xBB)约为0us，并非填写微秒。\n"
                 "此操作会停止投影，之后需重新准备。没有独立的输出使能开关。\n";
    if (!ReadNumber("输出端口", 1, 2, 1, output) ||
        !ReadNumber("极性反相: 0否 1是", 0, 1, 0, inverted) ||
        !ReadNumber("上升沿延迟编码", 0, 255, 187, rising)) return;
    if (output == 1 && !ReadNumber("下降沿延迟编码", 0, 255, 187, falling)) return;
    Report(dlp4500::ConfigureTriggerOut(output, inverted != 0, rising, falling));
}

void PrintHelp() {
    std::cout << "\n建议流程:\n"
                 "  1. 连接设备，查看设备信息和系统状态。\n"
                 "  2. 配置Flash序列，或使用GUI已配置的Flash固定曝光序列(trigger mode 1)。\n"
                 "  3. 按需设置LED电流和触发输出。\n"
                 "  4. 单独验证投影: 选择单次播放或循环播放。\n"
                 "  5. 配合相机: 先准备/校验，再让相机等待触发，最后启动已准备序列。\n"
                 "停止会关灯并清除准备状态。正常退出/输入结束会停止投影并关闭连接。\n"
                 "连接状态仅表示本地USB句柄状态；通信失败时请检查设备并重新连接。\n";
}

void PrintMenu() {
    std::cout << "\n========== DLP4500 控制台 ==========\n"
              << "连接状态: " << (dlp4500::IsConnected() ? "已连接" : "未连接") << "\n"
                 "  1 连接设备                 2 断开连接(停止并关灯)\n"
                 "  3 配置Flash图案序列\n"
                 "  4 准备/校验单次播放         5 准备/校验循环播放\n"
                 "  6 启动已准备序列\n"
                 "  7 单次播放                 8 循环播放\n"
                 "  9 停止投影并关灯\n"
                 " 10 设置RGB LED电流         11 配置触发输出\n"
                 " 12 查看设备信息            13 查看系统状态\n"
                 " 14 查看播放状态            15 查看图案顺序表\n"
                 " 16 查看触发配置            17 操作说明\n"
                 "  0 退出\n";
}
} // namespace

int main() {
#ifdef _WIN32
    const UINT previousCodePage = GetConsoleOutputCP();
    if (previousCodePage != 0) SetConsoleOutputCP(CP_UTF8);
#endif
    std::cout << "请选择1连接DLP4500。此程序不会自动开始投影。\n";
    bool running = true;
    while (running) {
        PrintMenu();
        unsigned int choice = 0;
        if (!ReadNumber("选择操作", 0, 17, 0, choice)) break;
        if (choice >= 3 && choice <= 16 && !dlp4500::IsConnected()) {
            std::cout << "请先选择1连接设备。\n";
            continue;
        }
        switch (choice) {
        case 0: running = false; break;
        case 1: Report(dlp4500::InitConnectionAndCommandLayer()); break;
        case 2: Report(dlp4500::CloseConnection()); break;
        case 3: ConfigureSequence(); break;
        case 4: Report(dlp4500::PreparePatternProjection(false)); break;
        case 5: Report(dlp4500::PreparePatternProjection(true)); break;
        case 6: Report(dlp4500::StartPatternSequence()); break;
        case 7: Report(dlp4500::PlayOnce()); break;
        case 8: Report(dlp4500::PlayContinually()); break;
        case 9: Report(dlp4500::StopProjection()); break;
        case 10: SetLed(); break;
        case 11: SetTrigger(); break;
        case 12: Report(dlp4500::PrintDeviceInfo()); break;
        case 13: Report(dlp4500::PrintSystemStatus()); break;
        case 14: Report(dlp4500::PrintPatternStatus()); break;
        case 15: Report(dlp4500::PrintPatternOrderTable()); break;
        case 16: Report(dlp4500::PrintTriggerConfig()); break;
        case 17: PrintHelp(); break;
        }
        if (!std::cin) break;
    }
    const bool closed = dlp4500::CloseConnection();
    if (!closed) Report(false);
    std::cout << "控制台已退出。\n";
#ifdef _WIN32
    if (previousCodePage != 0) SetConsoleOutputCP(previousCodePage);
#endif
    return closed ? 0 : 1;
}
