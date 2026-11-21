#pragma once

#include "manual_alignment.h"
#include <QWidget>

class QComboBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTableWidget;
class QTabWidget;
template<class T> class QFutureWatcher;

struct ManualAlignmentWork {
    ManualAlignmentSession session;
    QString error, message;
    bool replaceSession = false;
};

class ManualAlignmentPage final : public QWidget {
    Q_OBJECT
public:
    explicit ManualAlignmentPage(QWidget* parent = nullptr);
    ~ManualAlignmentPage() override;
    void importClouds(const QStringList& paths);
    void openProject(const QString& path);
    void saveProject(const QString& path);
    void exportAligned(const QString& parent);
    const ManualAlignmentSession& session() const { return session_; }

private:
    void chooseClouds();
    void rebuildCloudControls(int preferredSource = -1);
    void updatePairTable();
    void updateMarkers();
    void updateButtons();
    void updateReference();
    void updateMoving();
    void pickLandmark(bool source, const QVector3D& point);
    void invalidateFit();
    void calculate();
    void confirm();
    void showAligned();
    void finishWork();
    void setMessage(const QString& message, bool error = false);

    ManualAlignmentSession session_;
    QVector<ManualLandmarkPair> pairs_;
    ManualAlignmentFit fit_;
    bool fitted_ = false, busy_ = false;
    int moving_ = -1, reference_ = -1;
    QListWidget* clouds_ = nullptr;
    QComboBox *movingCombo_ = nullptr, *referenceCombo_ = nullptr, *exportFormat_ = nullptr;
    PointCloudViewer *sourceView_ = nullptr, *referenceView_ = nullptr, *resultView_ = nullptr;
    QTableWidget* pairsTable_ = nullptr;
    QTabWidget* views_ = nullptr;
    QLabel *progress_ = nullptr, *status_ = nullptr, *fitInfo_ = nullptr;
    QPushButton *import_ = nullptr, *restore_ = nullptr, *save_ = nullptr, *export_ = nullptr,
        *base_ = nullptr, *undo_ = nullptr, *clearSession_ = nullptr, *addPair_ = nullptr,
        *deletePair_ = nullptr, *clearPairs_ = nullptr, *calculate_ = nullptr, *confirm_ = nullptr;
    QFutureWatcher<ManualAlignmentWork>* watcher_ = nullptr;
};
