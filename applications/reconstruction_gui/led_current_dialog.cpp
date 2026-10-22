#include "led_current_dialog.h"
#include "ui_led_current_dialog.h"

#include <QPushButton>
#include <QSpinBox>

LedCurrentDialog::LedCurrentDialog(QWidget* parent)
    : QDialog(parent), ui_(new Ui::LedCurrentDialog) {
    ui_->setupUi(this);
    setModal(true);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);

    connect(ui_->readCurrentButton, &QPushButton::clicked,
            this, &LedCurrentDialog::readRequested);
    connect(ui_->redSetButton, &QPushButton::clicked, this,
        [this] { emit writeRequested(0, ui_->redCurrentSpin->value()); });
    connect(ui_->greenSetButton, &QPushButton::clicked, this,
        [this] { emit writeRequested(1, ui_->greenCurrentSpin->value()); });
    connect(ui_->blueSetButton, &QPushButton::clicked, this,
        [this] { emit writeRequested(2, ui_->blueCurrentSpin->value()); });
    connect(ui_->closeButton, &QPushButton::clicked, this, &QDialog::accept);
    updateControls();
}

LedCurrentDialog::~LedCurrentDialog() {
    delete ui_;
}

void LedCurrentDialog::setProjectorState(bool connected, bool busy, bool projecting) {
    connected_ = connected;
    busy_ = busy;
    projecting_ = projecting;
    if (!connected_) {
        haveReadback_ = false;
        ui_->redReadbackLabel->setText(QStringLiteral("未读取"));
        ui_->greenReadbackLabel->setText(QStringLiteral("未读取"));
        ui_->blueReadbackLabel->setText(QStringLiteral("未读取"));
    }
    updateControls();
}

void LedCurrentDialog::showReadback(bool success, int redMa, int greenMa, int blueMa,
                                    const QString& message) {
    if (!success) {
        haveReadback_ = false;
        ui_->redReadbackLabel->setText(QStringLiteral("读取失败"));
        ui_->greenReadbackLabel->setText(QStringLiteral("读取失败"));
        ui_->blueReadbackLabel->setText(QStringLiteral("读取失败"));
        ui_->statusLabel->setText(message);
        updateControls();
        return;
    }

    haveReadback_ = true;
    ui_->redReadbackLabel->setText(QStringLiteral("%1 mA").arg(redMa));
    ui_->greenReadbackLabel->setText(QStringLiteral("%1 mA").arg(greenMa));
    ui_->blueReadbackLabel->setText(QStringLiteral("%1 mA").arg(blueMa));
    ui_->statusLabel->setText(message);
    updateControls();
}

void LedCurrentDialog::showWriteback(bool success, bool readbackAvailable,
                                     int channel, int requestedMa,
                                     int redMa, int greenMa, int blueMa,
                                     const QString& message) {
    if (readbackAvailable) {
        haveReadback_ = true;
        ui_->redReadbackLabel->setText(QStringLiteral("%1 mA").arg(redMa));
        ui_->greenReadbackLabel->setText(QStringLiteral("%1 mA").arg(greenMa));
        ui_->blueReadbackLabel->setText(QStringLiteral("%1 mA").arg(blueMa));
    }
    if (success) {
        if (channel == 0) ui_->redCurrentSpin->setValue(requestedMa);
        else if (channel == 1) ui_->greenCurrentSpin->setValue(requestedMa);
        else if (channel == 2) ui_->blueCurrentSpin->setValue(requestedMa);
    }
    ui_->statusLabel->setText(message);
    updateControls();
}

void LedCurrentDialog::updateControls() {
    ui_->readCurrentButton->setEnabled(connected_ && !busy_);
    const bool canWrite = connected_ && !busy_ && !projecting_ && haveReadback_;
    for (auto* spin : {ui_->redCurrentSpin, ui_->greenCurrentSpin, ui_->blueCurrentSpin})
        spin->setEnabled(canWrite);
    ui_->redSetButton->setEnabled(canWrite);
    ui_->greenSetButton->setEnabled(canWrite);
    ui_->blueSetButton->setEnabled(canWrite);

    if (!connected_) ui_->statusLabel->setText(QStringLiteral("请先连接投影仪。"));
    else if (busy_) ui_->statusLabel->setText(QStringLiteral("投影仪操作中，请稍候。"));
    else if (projecting_) ui_->statusLabel->setText(QStringLiteral("投影已启动，请先停止投影后再写入。"));
    else if (!haveReadback_) ui_->statusLabel->setText(QStringLiteral("读取一次 RGB 电流后，可分别设置各通道。"));
}
