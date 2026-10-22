#pragma once

#include <QDialog>

namespace Ui {
class LedCurrentDialog;
}

class LedCurrentDialog final : public QDialog {
    Q_OBJECT

public:
    explicit LedCurrentDialog(QWidget* parent = nullptr);
    ~LedCurrentDialog() override;

    void setProjectorState(bool connected, bool busy, bool projecting);

public slots:
    void showReadback(bool success, int redMa, int greenMa, int blueMa,
                      const QString& message);
    void showWriteback(bool success, bool readbackAvailable, int channel, int requestedMa,
                       int redMa, int greenMa, int blueMa,
                       const QString& message);

signals:
    void readRequested();
    void writeRequested(int channel, int milliAmps);

private:
    void updateControls();

    Ui::LedCurrentDialog* ui_ = nullptr;
    bool connected_ = false;
    bool busy_ = false;
    bool projecting_ = false;
    bool haveReadback_ = false;
};
