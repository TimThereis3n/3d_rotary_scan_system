// Exercise the real Linux serial implementation against a pseudo terminal.
// The link wrapper redirects only explicit test paths; no hardware is opened.
#include "platform.h"

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unistd.h>

namespace {
std::string slavePath;
std::string lastPath;

void check(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

void checkOpen(const std::string& input, const std::string& expected) {
    SerialPort port;
    check(port.open(input), "serial open must accept the expected path");
    check(lastPath == expected && port.isOpen(), "serial path must be resolved before native open");
    port.close();
    check(!port.isOpen(), "serial close releases the pseudo terminal");
}
}

extern "C" int __real_open(const char* path, int flags, ...);

extern "C" int __wrap_open(const char* path, int flags, ...) {
    lastPath = path;
    if (lastPath == "/dev/ttyUSB_3drr_test" ||
        lastPath == "/dev/serial/by-id/3drr-test" || lastPath == "./serial-test")
        return __real_open(slavePath.c_str(), flags);
    // Refuse all unexpected paths, including the old bare-name regression.
    errno = ENOENT;
    return -1;
}

int main() {
    const int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) return 1;
    try {
        check(grantpt(master) == 0 && unlockpt(master) == 0, "create pseudo terminal");
        const char* slave = ptsname(master);
        check(slave != nullptr, "resolve pseudo terminal slave");
        slavePath = slave;
        checkOpen("ttyUSB_3drr_test", "/dev/ttyUSB_3drr_test");
        checkOpen("/dev/ttyUSB_3drr_test", "/dev/ttyUSB_3drr_test");
        checkOpen("/dev/serial/by-id/3drr-test", "/dev/serial/by-id/3drr-test");
        checkOpen("./serial-test", "./serial-test");
        std::ostringstream error;
        std::streambuf* previous = std::cerr.rdbuf(error.rdbuf());
        SerialPort missing;
        const bool opened = missing.open("ttyUSB_3drr_missing");
        std::cerr.rdbuf(previous);
        check(!opened && !missing.isOpen(), "missing devices must fail without becoming connected");
        check(lastPath == "/dev/ttyUSB_3drr_missing", "missing port also uses an absolute device path");
        check(error.str().find("/dev/ttyUSB_3drr_missing") != std::string::npos &&
              error.str().find("errno=" + std::to_string(ENOENT)) != std::string::npos,
              "open failure reports the resolved path and operating-system error");
        ::close(master);
        std::cout << "Linux serial path regression passed; no hardware or motion commands used.\n";
        return 0;
    } catch (const std::exception& error) {
        ::close(master);
        std::cerr << error.what() << '\n';
        return 1;
    }
}
