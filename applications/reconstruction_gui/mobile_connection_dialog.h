#pragma once

#include <QWidget>
#include <QJsonObject>
#include <QStringList>
#include <QSharedPointer>
#include <QList>
#include <functional>
#include <utility>

class QLabel;
class QPushButton;
class QProcess;
class QLineEdit;
class QComboBox;
class QSpinBox;
class QTemporaryDir;

struct MobilePublishAddress {
    QString label, address, interfaceId;
    bool wifi = false;
};

// Kept under the existing name for source compatibility; this is the embedded
// data publication page. Opening it never starts hardware or publishes results.
class MobileConnectionDialog : public QWidget {
public:
    explicit MobileConnectionDialog(QWidget* parent = nullptr, const QString& store = QString(),
        std::function<QList<MobilePublishAddress>()> networkAddresses = {});
    ~MobileConnectionDialog() override;
    bool loadPairing(const QString& path);
    void setLatestResults(const QString& cloud, bool meshReady, const QString& meshName,
                         std::function<QString()> meshSource);
    bool isPublishing() const;
    void setHostProgress(const QJsonObject& progress);
    void setCloudConverter(std::function<void(const QString&,const QString&)> converter) { cloudConverter_=std::move(converter); }

private:
    void exportPairing();
    void publishModel(bool mesh, bool latest);
    void publishFile(const QString& source, bool mesh, const QString& origin, const QString& name);
    void updateAvailability();
    void startLocalService();
    void runCommand(const QStringList& arguments);
    void startServer();
    void refreshNetworkAddresses(bool resumeService);
    void stopServer();
    void writeHostProgress();
    QString serviceScript() const;
    QString pythonProgram() const;
    QStringList pythonArguments() const;
    QString opensslProgram() const;
    enum class Operation { None, ResolvePython, Initialize, Pair, PrepareCloud, Publish };
    Operation operation_ = Operation::None;
    bool localIdentity_ = false;
    bool serving_ = false;
    bool serviceWanted_ = false;
    bool changingNetwork_ = false;
    bool addressChanged_ = false;
    QString preferredInterface_, serverAddress_;
    std::function<QList<MobilePublishAddress>()> networkAddresses_;
    bool meshReady_ = false;
    QString cloud_, meshName_, publishedOrigin_;
    QString resolvedPython_;
    std::function<QString()> meshSource_;
    std::function<void(const QString&,const QString&)> cloudConverter_;
    QSharedPointer<QTemporaryDir> preparedCloud_;
    QString store_;
    QByteArray pairing_;
    QJsonObject hostProgress_;
    QLabel* name_;
    QLabel* address_;
    QLabel* code_;
    QLabel* status_;
    QPushButton* export_;
    QPushButton* publish_;
    QPushButton* latestCloud_;
    QPushButton* localMesh_;
    QPushButton* latestMesh_;
    QPushButton* open_;
    QLabel* cloudStatus_;
    QLabel* meshStatus_;
    QProcess* process_;
    QProcess* server_;
    QByteArray serverOutput_;
    QLineEdit* python_ = nullptr;
    QLineEdit* openssl_ = nullptr;
    QComboBox* addressChoice_ = nullptr;
    QSpinBox* port_ = nullptr;
    QPushButton* serviceButton_ = nullptr;
    QWidget* settings_ = nullptr;
};
