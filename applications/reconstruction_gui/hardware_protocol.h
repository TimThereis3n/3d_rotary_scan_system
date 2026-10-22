#pragma once

#include <QByteArray>
#include <QString>
#include <memory>

class QTextDecoder;

// Same 10-byte USART frame as PLATFORMCtrl::sendFrame. B is a mechanical
// angle, not the obsolete PWM/home constants in the legacy platform header.
QByteArray platformCommandFrame(int panSpeed, int tiltAngle);

class SerialReceiveDecoder {
public:
    SerialReceiveDecoder();
    ~SerialReceiveDecoder();
    void configure(bool hex, const QString& encoding);
    void reset();
    QString decode(const QByteArray& bytes);

private:
    bool hex_ = true;
    QString encoding_ = QStringLiteral("GBK");
    std::unique_ptr<QTextDecoder> decoder_;
};
