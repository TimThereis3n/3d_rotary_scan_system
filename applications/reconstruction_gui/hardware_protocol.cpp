#include "hardware_protocol.h"

#include <QTextCodec>
#include <stdexcept>

QByteArray platformCommandFrame(int panSpeed, int tiltAngle) {
    if (panSpeed < -127 || panSpeed > 127 || tiltAngle < 0 || tiltAngle > 180)
        throw std::invalid_argument("Platform speed/angle outside firmware range.");
    QByteArray frame(10, '\0');
    frame[0] = static_cast<char>(0xff);
    frame[1] = static_cast<char>(0xfe);
    frame[2] = static_cast<char>(static_cast<unsigned char>(panSpeed));
    frame[3] = static_cast<char>(tiltAngle);
    frame[9] = static_cast<char>(static_cast<unsigned char>(frame[2]) ^
                                 static_cast<unsigned char>(frame[3]));
    return frame;
}

SerialReceiveDecoder::SerialReceiveDecoder() { reset(); }
SerialReceiveDecoder::~SerialReceiveDecoder() = default;

void SerialReceiveDecoder::configure(bool hex, const QString& encoding) {
    if (hex == hex_ && encoding == encoding_) return;
    hex_ = hex;
    encoding_ = encoding;
    reset();
}

void SerialReceiveDecoder::reset() {
    auto* codec = QTextCodec::codecForName(encoding_.toLatin1());
    if (!codec) throw std::invalid_argument("Unsupported serial text encoding.");
    decoder_.reset(codec->makeDecoder());
}

QString SerialReceiveDecoder::decode(const QByteArray& bytes) {
    if (bytes.isEmpty()) return {};
    if (hex_) return QString::fromLatin1(bytes.toHex(' ').toUpper()) + QLatin1Char(' ');
    // Preserve multi-byte characters split across readyRead() deliveries.
    return decoder_->toUnicode(bytes);
}
