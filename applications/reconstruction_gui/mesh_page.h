#pragma once

#include "mesh_processing.h"
#include <QWidget>
#include <memory>

class QLineEdit;
class QPushButton;
class QDoubleSpinBox;
class QSpinBox;
class QCheckBox;
class QComboBox;
class QLabel;
class PointCloudViewer;
class QTemporaryDir;
template <typename T> class QFutureWatcher;

class MeshPage final : public QWidget {
    Q_OBJECT
public:
    explicit MeshPage(QWidget* parent = nullptr);
    ~MeshPage() override;
    void setFusedPointCloud(const QString& path);
    void startMeshing();
    bool isProcessing() const;
    const MeshResult& result() const;
    bool hasLatestPublication() const;
    QString latestPublicationName() const;
    QString saveLatestForPublishing();
    void invalidateLatestPublication();
signals:
    void publicationStateChanged();
private:
    void setBusy(bool busy);
    void importMesh();
    void exportMesh();
    QString fusedPath_, processedPath_;
    QLineEdit* input_ = nullptr;
    QPushButton* browse_ = nullptr;
    QPushButton* useFused_ = nullptr;
    QPushButton* start_ = nullptr;
    QPushButton* import_ = nullptr;
    QPushButton* export_ = nullptr;
    QDoubleSpinBox* voxel_ = nullptr;
    QDoubleSpinBox* edge_ = nullptr;
    QDoubleSpinBox* hole_ = nullptr;
    QSpinBox* normals_ = nullptr;
    QCheckBox* fill_ = nullptr;
    QComboBox* method_ = nullptr;
    QSpinBox* closedDepth_ = nullptr;
    QCheckBox* bottom_ = nullptr;
    QCheckBox* fitBase_ = nullptr;
    QComboBox* bottomDirection_ = nullptr;
    QDoubleSpinBox* bottomInset_ = nullptr;
    QLabel* status_ = nullptr;
    PointCloudViewer* viewer_ = nullptr;
    QFutureWatcher<MeshResult>* watcher_ = nullptr;
    MeshResult mesh_;
    bool importing_ = false;
    bool importedModel_ = false;
    QString pendingModelPath_;
    bool latestPublicationReady_ = false;
    quint64 publicationRevision_ = 0, runningPublicationRevision_ = 0;
    std::unique_ptr<QTemporaryDir> publicationDirectory_;
};
