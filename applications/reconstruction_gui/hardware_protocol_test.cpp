#include "hardware_protocol.h"

#include <QCoreApplication>
#include <stdexcept>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main(int argc, char* argv[]) {
    QCoreApplication app(argc, argv);

    const auto positive = platformCommandFrame(75, 90);
    check(positive.size() == 10, "platform frame length");
    check(static_cast<unsigned char>(positive[0]) == 0xff &&
          static_cast<unsigned char>(positive[1]) == 0xfe &&
          static_cast<unsigned char>(positive[2]) == 75 &&
          static_cast<unsigned char>(positive[3]) == 90 &&
          static_cast<unsigned char>(positive[9]) == (75 ^ 90), "positive PAN frame");
    const auto negative = platformCommandFrame(-100, 90);
    check(static_cast<unsigned char>(negative[2]) == 156 &&
          static_cast<unsigned char>(negative[9]) == (156 ^ 90), "negative PAN frame");

    bool rejected = false;
    try { (void)platformCommandFrame(128, 90); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "out-of-range PAN speed rejection");
    rejected = false;
    try { (void)platformCommandFrame(0, 181); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "out-of-range arm angle rejection");

    SerialReceiveDecoder decoder;
    decoder.configure(true, QStringLiteral("GBK"));
    check(decoder.decode(QByteArray::fromHex("ff00")) == QStringLiteral("FF 00 "), "HEX receive format");
    decoder.configure(false, QStringLiteral("GBK"));
    check(decoder.decode(QByteArray::fromHex("d6")).isEmpty(), "GBK partial character buffering");
    check(decoder.decode(QByteArray::fromHex("d0")) == QStringLiteral("中"), "GBK split character decoding");
    decoder.configure(false, QStringLiteral("UTF-8"));
    check(decoder.decode(QByteArray::fromHex("e4b8")).isEmpty(), "UTF-8 partial character buffering");
    check(decoder.decode(QByteArray::fromHex("ad")) == QStringLiteral("中"), "UTF-8 split character decoding");
    return 0;
}
