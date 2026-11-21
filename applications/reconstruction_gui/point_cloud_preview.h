#pragma once

#include <QDialog>
#include <QString>

namespace Ui {
class PointCloudPreviewDialog;
}

struct PointCloudLoadResult;
template <typename T> class QFutureWatcher;
class PointCloudViewer;
class QComboBox;

class PointCloudPreviewDialog final : public QDialog {
    Q_OBJECT

public:
    explicit PointCloudPreviewDialog(QWidget* parent = nullptr, bool embedded = false);
    ~PointCloudPreviewDialog() override;

    void openPointCloud(const QString& path);
    void refreshPointCloud(const QString& path);
    void setToolPanel(QWidget* panel);
    PointCloudViewer* viewer() const { return viewer_; }
    QString pointCloudPath() const { return loadedPath_; }

signals:
    void toolPanelToggled(bool expanded);

public slots:
    void reject() override;

private:
    void choosePointCloud();
    void updateFileInfo(const QString& path);
    void finishPointCloudLoad();
    void updateControlSummary();
    void applyViewerControls();
    void saveScreenshot();
    void exportPointCloud();

    QString loadMessage_ = QStringLiteral("未加载点云");
    QString loadingPath_;
    QString queuedPath_;
    QString loadedPath_;
    bool embedded_ = false;
    PointCloudViewer* viewer_ = nullptr;
    QComboBox* groupCombo_ = nullptr;
    QFutureWatcher<PointCloudLoadResult>* loadWatcher_ = nullptr;
    QFutureWatcher<QString>* exportWatcher_ = nullptr;
    Ui::PointCloudPreviewDialog* ui_ = nullptr;
};
