#include "mobile_connection_dialog.h"
#include "point_cloud_formats.h"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QComboBox>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QFormLayout>
#include <QGroupBox>
#include <QMessageBox>
#include <QNetworkInterface>
#include <QPixmap>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSpinBox>
#include <QScrollArea>
#include <QToolButton>
#include <QStandardPaths>
#include <QUrl>
#include <QVBoxLayout>
#include <QTemporaryDir>
#include <QTimer>
#include <QSignalBlocker>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <stdexcept>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
QString defaultStore() {
#ifdef Q_OS_WIN
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/mobile-models");
#else
    return QDir::homePath() + QStringLiteral("/.local/share/scan-companion");
#endif
}
QString findPython() {
#ifdef Q_OS_WIN
    const QStringList names{QStringLiteral("py"), QStringLiteral("python3"), QStringLiteral("python")};
#else
    const QStringList names{QStringLiteral("python3"), QStringLiteral("python")};
#endif
    for (const auto& name : names) {
        const auto path = QStandardPaths::findExecutable(name);
        if (!path.isEmpty() && !QDir::fromNativeSeparators(path).contains(QStringLiteral("/WindowsApps/"), Qt::CaseInsensitive)) return path;
    }
    return {};
}
QList<MobilePublishAddress> localAddresses() {
    QList<MobilePublishAddress> result;
    for(const auto& iface : QNetworkInterface::allInterfaces()) {
        if(!(iface.flags() & QNetworkInterface::IsUp) || !(iface.flags() & QNetworkInterface::IsRunning) ||
           (iface.flags() & QNetworkInterface::IsLoopBack)) continue;
        for(const auto& entry : iface.addressEntries()) {
            const auto ip=entry.ip();
            if(ip.protocol()!=QAbstractSocket::IPv4Protocol || ip.isLoopback() || ip.toString().startsWith(QStringLiteral("169.254."))) continue;
            result.append({iface.humanReadableName()+QStringLiteral(" · ")+ip.toString(),ip.toString(),iface.name(),iface.type()==QNetworkInterface::Wifi});
        }
    }
    return result;
}
}

MobileConnectionDialog::MobileConnectionDialog(QWidget* parent, const QString& store,
    std::function<QList<MobilePublishAddress>()> networkAddresses)
    : QWidget(parent), networkAddresses_(networkAddresses ? std::move(networkAddresses) : localAddresses),
      store_(store.isEmpty() ? defaultStore() : store) {
    setObjectName(QStringLiteral("dataPublicationPage"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 14);
    layout->setSpacing(12);
    auto* title = new QLabel(QStringLiteral("数据发布"), this);
    QFont font = title->font(); font.setPointSize(17); font.setBold(true); title->setFont(font);
    layout->addWidget(title);
    layout->addWidget(new QLabel(QStringLiteral("选择本地文件或本次完成的结果，发布给手机查看。"), this));
    auto* scroll = new QScrollArea(this); scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll); auto* columns = new QHBoxLayout(content); columns->setContentsMargins(0, 0, 0, 0); columns->setSpacing(16);
    auto* publishing = new QWidget(content); auto* publishLayout = new QVBoxLayout(publishing); publishLayout->setContentsMargins(0, 0, 0, 0); publishLayout->setSpacing(14);
    columns->addWidget(publishing, 5);
    auto* connection = new QGroupBox(QStringLiteral("手机连接"), content); connection->setMinimumWidth(330); connection->setMaximumWidth(460);
    auto* connectionLayout = new QVBoxLayout(connection); connectionLayout->setSpacing(12); columns->addWidget(connection, 3);
    scroll->setWidget(content); layout->addWidget(scroll, 1);
    auto* help = new QLabel(QStringLiteral("1  启用本机发布\n2  手机与本机连接同一网络，在“连接扫描仪”中扫码\n3  发布模型后，在手机刷新接收"), this);
    help->setWordWrap(true); connectionLayout->addWidget(help);
    name_ = new QLabel(this); name_->setObjectName(QStringLiteral("mobileDeviceName")); connectionLayout->addWidget(name_);
    address_ = new QLabel(this); address_->setTextInteractionFlags(Qt::TextSelectableByMouse); connectionLayout->addWidget(address_);
    code_ = new QLabel(this); code_->setObjectName(QStringLiteral("mobilePairingCode")); code_->setAlignment(Qt::AlignCenter); code_->setMinimumHeight(300);
    connectionLayout->addWidget(code_, 1);
    status_ = new QLabel(this); status_->setWordWrap(true); status_->setObjectName(QStringLiteral("mobileConnectionStatus"));
    auto* clouds = new QGroupBox(QStringLiteral("点云"), this);
    auto* cloudLayout = new QVBoxLayout(clouds);
    cloudStatus_ = new QLabel(clouds); cloudStatus_->setWordWrap(true); cloudStatus_->setTextFormat(Qt::PlainText); cloudLayout->addWidget(cloudStatus_);
    auto* cloudActions = new QHBoxLayout;
    publish_ = new QPushButton(QStringLiteral("选择本地点云并发布…"), clouds); publish_->setObjectName(QStringLiteral("publishMobileModel")); cloudActions->addWidget(publish_);
    latestCloud_ = new QPushButton(QStringLiteral("发送最新重建点云"), clouds); latestCloud_->setObjectName(QStringLiteral("publishLatestCloud")); cloudActions->addWidget(latestCloud_);
    cloudLayout->addLayout(cloudActions); publishLayout->addWidget(clouds);
    auto* meshes = new QGroupBox(QStringLiteral("三维网格模型"), this);
    auto* meshLayout = new QVBoxLayout(meshes);
    meshStatus_ = new QLabel(meshes); meshStatus_->setWordWrap(true); meshStatus_->setTextFormat(Qt::PlainText); meshLayout->addWidget(meshStatus_);
    auto* meshActions = new QHBoxLayout;
    localMesh_ = new QPushButton(QStringLiteral("选择本地网格并发布…"), meshes); localMesh_->setObjectName(QStringLiteral("publishLocalMesh")); meshActions->addWidget(localMesh_);
    latestMesh_ = new QPushButton(QStringLiteral("发送本次网格化模型"), meshes); latestMesh_->setObjectName(QStringLiteral("publishLatestMesh")); meshActions->addWidget(latestMesh_);
    meshLayout->addLayout(meshActions); publishLayout->addWidget(meshes);
    export_ = new QPushButton(QStringLiteral("导出连接文件"), this); connectionLayout->addWidget(export_);
    open_ = new QPushButton(QStringLiteral("选择已有连接文件…"), this); connectionLayout->addWidget(open_);
    auto* service = new QGroupBox(QStringLiteral("发布服务"), publishing); auto* serviceLayout = new QVBoxLayout(service); publishLayout->addWidget(service);
    QSettings preferences(QSettings::defaultFormat(),QSettings::UserScope,QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
    preferences.beginGroup(QStringLiteral("mobilePublish"));
    settings_ = new QWidget(this);
    auto* form = new QFormLayout(settings_); form->setContentsMargins(0, 0, 0, 0);
    addressChoice_ = new QComboBox(settings_);
    addressChoice_->setObjectName(QStringLiteral("mobileAddressCombo"));
    const auto savedAddress = preferences.value(QStringLiteral("address")).toString();
    preferredInterface_ = preferences.value(QStringLiteral("interface")).toString();
    int wifiChoice = -1;
    int interfaceChoice = -1;
    for (const auto& entry : networkAddresses_()) {
        addressChoice_->addItem(entry.label, entry.address);
        const auto index=addressChoice_->count()-1;
        addressChoice_->setItemData(index,entry.interfaceId,Qt::UserRole+1);
        if(entry.wifi && wifiChoice<0)wifiChoice=index;
        if(entry.interfaceId==preferredInterface_ && interfaceChoice<0)interfaceChoice=index;
    }
    const int selected = addressChoice_->findData(savedAddress);
    if (selected >= 0) addressChoice_->setCurrentIndex(selected);
    else if (interfaceChoice >= 0) addressChoice_->setCurrentIndex(interfaceChoice);
    else if (wifiChoice >= 0) addressChoice_->setCurrentIndex(wifiChoice);
    auto* network = new QWidget(this); auto* networkRow = new QHBoxLayout(network); networkRow->setContentsMargins(0, 0, 0, 0);
    networkRow->addWidget(new QLabel(QStringLiteral("本机网络"), network)); networkRow->addWidget(addressChoice_, 1);
    port_ = new QSpinBox(network); port_->setRange(1024, 65535); port_->setValue(preferences.value(QStringLiteral("port"), 8443).toInt());
    port_->setObjectName(QStringLiteral("mobilePortSpin"));
    networkRow->addWidget(new QLabel(QStringLiteral("端口"), network)); networkRow->addWidget(port_); serviceLayout->addWidget(network);
    const auto executableField = [&](const QString& title, const QString& key, QLineEdit*& edit) {
        auto* field = new QWidget(settings_); auto* line = new QHBoxLayout(field); line->setContentsMargins(0, 0, 0, 0);
        edit = new QLineEdit(preferences.value(key).toString(), field); edit->setPlaceholderText(QStringLiteral("留空时自动查找")); line->addWidget(edit, 1);
        auto* browse = new QPushButton(QStringLiteral("选择…"), field); line->addWidget(browse);
        auto* target = edit;
        connect(browse, &QPushButton::clicked, this, [this, title, target] {
            const auto path = QFileDialog::getOpenFileName(this, title, QString(),
#ifdef Q_OS_WIN
                QStringLiteral("程序 (*.exe)"));
#else
                QStringLiteral("所有文件 (*)"));
#endif
            if (!path.isEmpty()) target->setText(path);
        });
        form->addRow(title, field);
    };
    executableField(QStringLiteral("Python 3.10+"), QStringLiteral("python"), python_);
    python_->setObjectName(QStringLiteral("mobilePythonEdit"));
    connect(python_, &QLineEdit::textChanged, this, [this] { resolvedPython_.clear(); });
    executableField(QStringLiteral("OpenSSL"), QStringLiteral("openssl"), openssl_);
    auto* settingsToggle = new QToolButton(this); settingsToggle->setText(QStringLiteral("本机服务设置 ▾")); settingsToggle->setCheckable(true);
    connect(settingsToggle, &QToolButton::toggled, settings_, &QWidget::setVisible);
    serviceLayout->addWidget(settingsToggle); serviceLayout->addWidget(settings_); settings_->hide();
    serviceButton_ = new QPushButton(QStringLiteral("启用本机发布"), this); serviceButton_->setObjectName(QStringLiteral("mobileServiceButton")); serviceLayout->addWidget(serviceButton_);
    connect(serviceButton_, &QPushButton::clicked, this, [this] {
        if(isPublishing()) return;
        if(serviceWanted_ || server_->state()!=QProcess::NotRunning) {
            serviceWanted_=false;stopServer();updateAvailability();status_->setText(QStringLiteral("本机发布已停止。"));
        } else startLocalService();
    });
    auto* state = new QGroupBox(QStringLiteral("发布状态"), publishing); auto* stateLayout = new QVBoxLayout(state); stateLayout->addWidget(status_); publishLayout->addWidget(state);
    publishLayout->addStretch(1);
    process_ = new QProcess(this);
    server_ = new QProcess(this);
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    process_->setProcessEnvironment(environment); server_->setProcessEnvironment(environment);
#ifdef Q_OS_WIN
    for (auto* child : {process_, server_}) child->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) { args->flags |= CREATE_NO_WINDOW; });
#endif
    connect(open_, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("选择扫描仪连接文件"), store_, QStringLiteral("连接文件 (*.scanpair)"));
        if (!path.isEmpty()) loadPairing(path);
    });
    connect(export_, &QPushButton::clicked, this, &MobileConnectionDialog::exportPairing);
    connect(publish_, &QPushButton::clicked, this, [this] { publishModel(false, false); });
    connect(latestCloud_, &QPushButton::clicked, this, [this] { publishModel(false, true); });
    connect(localMesh_, &QPushButton::clicked, this, [this] { publishModel(true, false); });
    connect(latestMesh_, &QPushButton::clicked, this, [this] { publishModel(true, true); });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        if(operation_!=Operation::Publish)serviceWanted_=false;
        preparedCloud_.reset();
        operation_ = Operation::None; updateAvailability();
        status_->setText(QStringLiteral("操作未完成：无法运行模型服务。请在本机服务设置中选择 Python 3.10+，再重试。"));
    });
    connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus state) {
        // Do not echo process arguments, credentials or arbitrary service output.
        const auto output = process_->readAllStandardOutput(); process_->readAllStandardError();
        const auto completed = operation_; operation_ = Operation::None;
        if(completed==Operation::Publish) preparedCloud_.reset();
        if (exitCode != 0 || state != QProcess::NormalExit) {
            if(completed!=Operation::Publish)serviceWanted_=false;
            if (completed == Operation::Pair)
                status_->setText(QStringLiteral("连接信息或二维码生成失败。请确认 mobile_service/qr_vendor 文件夹完整，且本机数据目录可读写，再重新启用。本机已有身份和模型保留。"));
            else if (completed == Operation::ResolvePython)
                status_->setText(QStringLiteral("未找到可用的 Python 3 解释器，请在本机服务设置中直接选择 Python 解释器。"));
            else if (completed == Operation::Initialize)
                status_->setText(QStringLiteral("本机身份初始化未完成。请检查 OpenSSL 设置和数据目录权限后重试；已有身份不会自动重建。"));
            else
                status_->setText(QStringLiteral("发布未完成。请确认文件已保存完成、点云/网格分类正确、格式受支持且存储空间充足，再重试。"));
            updateAvailability(); return;
        }
        if (completed == Operation::ResolvePython) {
            const auto executable = QString::fromUtf8(output).trimmed();
            if (!QFileInfo(executable).isFile() || QFileInfo(executable).completeBaseName().compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0) {
                serviceWanted_=false;
                status_->setText(QStringLiteral("未找到实际 Python 解释器，请在本机服务设置中选择 Python 解释器。")); updateAvailability(); return;
            }
            resolvedPython_ = executable;
            startLocalService();
        } else if (completed == Operation::Initialize) {
            operation_ = Operation::Pair;
            runCommand({QStringLiteral("pairing"), QStringLiteral("--address"), QStringLiteral("https://%1:%2").arg(addressChoice_->currentData().toString()).arg(port_->value())});
        } else if (completed == Operation::Pair) {
            if (loadPairing(QDir(store_).filePath(QStringLiteral("device.scanpair")))) startServer();
        } else if (completed == Operation::Publish) {
            status_->setText(publishedOrigin_ + QStringLiteral("已发布。在手机“扫描仪上的模型”刷新接收；请保持本机程序打开。"));
            updateAvailability();
        }
    });
    connect(server_, &QProcess::readyReadStandardOutput, this, [this] {
        serverOutput_ += server_->readAllStandardOutput();
        if (serverOutput_.contains("Model service listening on")) {
            serving_ = true; status_->setText(addressChanged_ ? QStringLiteral("网络地址已更新，本机发布已恢复。请在手机重新扫码连接，已保存的模型不受影响。") : QStringLiteral("本机发布已启用。手机连接本机后刷新接收。"));
            addressChanged_=false;
            writeHostProgress();
            updateAvailability();
        }
        if (serverOutput_.size() > 4096) serverOutput_ = serverOutput_.right(4096);
    });
    connect(server_, &QProcess::readyReadStandardError, this, [this] { server_->readAllStandardError(); });
    connect(server_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
        serving_ = false;if(!changingNetwork_)serviceWanted_=false;
        updateAvailability(); status_->setText(QStringLiteral("本机服务无法启动，请检查 Python、网络地址和端口设置。"));
    });
    connect(server_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus) {
        const bool wasServing = serving_; serving_ = false;
        if(!changingNetwork_)serviceWanted_=false;
        updateAvailability();if(changingNetwork_)return;
        if (wasServing || code != 0) status_->setText(QStringLiteral("本机发布服务已停止或端口被占用，请检查服务设置后重新启用。"));
    });
    loadPairing(QDir(store_).filePath(QStringLiteral("device.scanpair")));
    refreshNetworkAddresses(false);
    auto* networkTimer=new QTimer(this);
    connect(networkTimer,&QTimer::timeout,this,[this]{refreshNetworkAddresses(true);});
    networkTimer->start(3000);
}

void MobileConnectionDialog::stopServer() {
    serving_=false;
    if(server_->state()==QProcess::NotRunning)return;
    server_->terminate();
    if(!server_->waitForFinished(1000)){server_->kill();server_->waitForFinished(1000);}
}

void MobileConnectionDialog::refreshNetworkAddresses(bool resumeService) {
    // Publication/conversion must finish before restarting its owned server.
    if(isPublishing())return;
    const auto entries=networkAddresses_();
    const auto previous=addressChoice_->currentData().toString();
    const auto adapter=addressChoice_->currentData(Qt::UserRole+1).toString();
    if(!adapter.isEmpty())preferredInterface_=adapter;
    bool same=entries.size()==addressChoice_->count();
    for(int i=0;same && i<entries.size();++i)
        same=entries[i].address==addressChoice_->itemData(i).toString() && entries[i].interfaceId==addressChoice_->itemData(i,Qt::UserRole+1).toString() && entries[i].label==addressChoice_->itemText(i);
    if(!same) {
        const QSignalBlocker block(addressChoice_);
        addressChoice_->clear();int chosen=-1,byInterface=-1,wifi=-1;
        for(const auto& entry:entries) {
            const int index=addressChoice_->count();addressChoice_->addItem(entry.label,entry.address);
            addressChoice_->setItemData(index,entry.interfaceId,Qt::UserRole+1);
            if(entry.address==previous)chosen=index;
            if(entry.interfaceId==preferredInterface_ && byInterface<0)byInterface=index;
            if(entry.wifi && wifi<0)wifi=index;
        }
        // An enabled publisher stays on its selected adapter, including during
        // Wi-Fi loss. Do not fall back to a VPN or virtual adapter automatically.
        addressChoice_->setCurrentIndex(chosen>=0 ? chosen : byInterface>=0 ? byInterface : serviceWanted_ && !preferredInterface_.isEmpty() ? -1 : wifi>=0 ? wifi : entries.isEmpty() ? -1 : 0);
    }
    const auto current=addressChoice_->currentData().toString();
    if(server_->state()!=QProcess::NotRunning && serverAddress_!=current) {
        changingNetwork_=true;stopServer();changingNetwork_=false;addressChanged_=true;
    }
    if(localIdentity_ && !pairing_.isEmpty() && QUrl(QJsonDocument::fromJson(pairing_).object().value(QStringLiteral("address")).toString()).host()!=current) {
        addressChanged_=true;pairing_.clear();address_->clear();code_->clear();
        code_->setText(current.isEmpty() ? QStringLiteral("连接网络后更新连接码") : QStringLiteral("网络地址已变化\n启用本机发布后更新连接码"));
        status_->setText(QStringLiteral("网络地址已变化。连接码更新后，请在手机重新扫码；无需重建身份或删除模型。"));
    }
    updateAvailability();
    if(serviceWanted_ && current.isEmpty())status_->setText(QStringLiteral("网络已断开。连接网络后自动恢复本机发布并更新连接码。"));
    if(resumeService && serviceWanted_ && server_->state()==QProcess::NotRunning && !current.isEmpty())startLocalService();
}

bool MobileConnectionDialog::loadPairing(const QString& path) {
    if (process_->state() != QProcess::NotRunning) return false;
    localIdentity_ = false;
    pairing_.clear(); name_->clear(); address_->clear(); code_->clear();
    export_->setEnabled(false); publish_->setEnabled(false);
    const auto fail = [this] {
        code_->setText(QStringLiteral("启用本机发布后显示连接码"));
        status_->setText(QStringLiteral("请先点击“启用本机发布”；如未找到 Python / OpenSSL，可展开“本机服务设置”选择。"));
        updateAvailability();
        return false;
    };
    QFile file(path);
    if (file.size() <= 0 || file.size() > 8192 || !file.open(QIODevice::ReadOnly)) return fail();
    const auto bytes = file.readAll();
    const auto value = QJsonDocument::fromJson(bytes).object();
    const QUrl url(value.value(QStringLiteral("address")).toString());
    const QString token = value.value(QStringLiteral("token")).toString();
    const QString id = value.value(QStringLiteral("device_id")).toString();
    const QString fingerprint = value.value(QStringLiteral("fingerprint")).toString();
    const QRegularExpression hex(QStringLiteral("^[a-fA-F0-9]{64}$"));
    const QRegularExpression secret(QStringLiteral("^[A-Za-z0-9_-]{32,128}$"));
    if (value.value(QStringLiteral("version")).toInt() != 1 || !url.isValid() || url.scheme() != QStringLiteral("https") ||
        url.host().isEmpty() || !url.userInfo().isEmpty() || !url.query().isEmpty() || !url.fragment().isEmpty() ||
        (!url.path().isEmpty() && url.path() != QStringLiteral("/")) || id.isEmpty() || id.size() > 128 ||
        value.value(QStringLiteral("name")).toString().trimmed().isEmpty() || !hex.match(fingerprint).hasMatch() || !secret.match(token).hasMatch()) return fail();
    const QDir directory(QFileInfo(path).absolutePath());
    QFile config(directory.filePath(QStringLiteral("config.json")));
    bool localIdentity = false;
    if (config.exists()) {
        if (!config.open(QIODevice::ReadOnly) || config.size() > 8192) return fail();
        const auto identity = QJsonDocument::fromJson(config.readAll()).object();
        if (identity.value(QStringLiteral("device_id")).toString() != id || identity.value(QStringLiteral("token")).toString() != token) return fail();
        QFile certificate(directory.filePath(QStringLiteral("cert.pem")));
        if (!certificate.open(QIODevice::ReadOnly) || certificate.size() > 32768) return fail();
        auto pem = certificate.readAll();
        pem.replace("-----BEGIN CERTIFICATE-----", ""); pem.replace("-----END CERTIFICATE-----", "");
        const auto der = QByteArray::fromBase64(pem);
        if (der.isEmpty() || QString::fromLatin1(QCryptographicHash::hash(der, QCryptographicHash::Sha256).toHex()).compare(fingerprint, Qt::CaseInsensitive) != 0) return fail();
        localIdentity = true;
    }
    pairing_ = bytes;
    name_->setTextFormat(Qt::PlainText); name_->setText(value.value(QStringLiteral("name")).toString());
    address_->setTextFormat(Qt::PlainText); address_->setText(url.toDisplayString());
    // The service generates this image alongside device.scanpair. An exported
    // connection file without a local identity never trusts a neighbouring image.
    const QPixmap image(localIdentity ? directory.filePath(QStringLiteral("pairing.png")) : QString());
    if (!image.isNull()) code_->setPixmap(image.scaled(320, 320, Qt::KeepAspectRatio, Qt::FastTransformation));
    else code_->setText(QStringLiteral("暂无连接码图片\n可导出连接文件，在手机“其他连接方式”中导入"));
    localIdentity_ = localIdentity;
    if (localIdentity) {
        store_ = directory.absolutePath();
        // Reuse the existing Jetson pairing endpoint instead of silently
        // selecting a different adapter when opening the upgraded GUI.
        const int selected=addressChoice_->findData(url.host());
        if(selected>=0)addressChoice_->setCurrentIndex(selected);
        port_->setValue(url.port(8443));
    }
    status_->setText(QStringLiteral("连接码和连接文件包含访问凭据，请注意个人隐私。"));
    updateAvailability();
    return true;
}

void MobileConnectionDialog::exportPairing() {
    if (pairing_.isEmpty()) return;
    const auto destination = QFileDialog::getSaveFileName(this, QStringLiteral("导出连接文件"), QStringLiteral("device.scanpair"), QStringLiteral("连接文件 (*.scanpair)"));
    if (destination.isEmpty()) return;
    QSaveFile file(destination);
    if (!file.open(QIODevice::WriteOnly)) { status_->setText(QStringLiteral("导出失败，请选择可写入的位置。")); return; }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(pairing_) != pairing_.size() || !file.commit()) status_->setText(QStringLiteral("导出失败，请检查剩余空间后重试。"));
    else status_->setText(QStringLiteral("连接文件已导出。在手机“连接扫描仪 → 其他连接方式”中导入。"));
}

MobileConnectionDialog::~MobileConnectionDialog() {
    // These are only this window's children, never an externally started service.
    for (auto* child : {process_, server_}) {
        child->disconnect(this);
        if (child->state() != QProcess::NotRunning) {
            child->terminate();
            if (!child->waitForFinished(1000)) { child->kill(); child->waitForFinished(1000); }
        }
    }
}

void MobileConnectionDialog::setHostProgress(const QJsonObject& progress) {
    hostProgress_=progress; writeHostProgress();
}

void MobileConnectionDialog::writeHostProgress() {
    if(!localIdentity_ || !serving_ || hostProgress_.isEmpty()) return;
    QSaveFile file(QDir(store_).filePath(QStringLiteral("host_status.json")));
    if(!file.open(QIODevice::WriteOnly)) return;
    file.setPermissions(QFileDevice::ReadOwner|QFileDevice::WriteOwner);
    const auto bytes=QJsonDocument(hostProgress_).toJson(QJsonDocument::Compact);
    if(file.write(bytes)==bytes.size()) file.commit();
}

void MobileConnectionDialog::setLatestResults(const QString& cloud, bool meshReady, const QString& meshName,
                                             std::function<QString()> meshSource) {
    cloud_ = cloud; meshReady_ = meshReady; meshName_ = meshName; meshSource_ = std::move(meshSource);
    updateAvailability();
}

bool MobileConnectionDialog::isPublishing() const {
    return operation_ != Operation::None || process_->state() != QProcess::NotRunning || server_->state() == QProcess::Starting;
}

void MobileConnectionDialog::updateAvailability() {
    const bool busy = isPublishing();
    bool ready = localIdentity_ && !busy;
    ready = ready && serving_;
    publish_->setEnabled(ready); localMesh_->setEnabled(ready);
    const bool cloudAvailable = !cloud_.isEmpty() && QFileInfo(cloud_).isFile();
    latestCloud_->setEnabled(ready && cloudAvailable);
    latestMesh_->setEnabled(ready && meshReady_ && bool(meshSource_));
    cloudStatus_->setText(cloudAvailable ? QStringLiteral("本次重建结果：") + QFileInfo(cloud_).fileName() : QStringLiteral("本次尚无已完成的重建点云，仍可选择本地文件。"));
    cloudStatus_->setToolTip(cloud_);
    meshStatus_->setText(meshReady_ ? QStringLiteral("本次网格化结果：") + meshName_ : QStringLiteral("本次尚无已完成的网格，仍可选择本地网格文件。"));
    export_->setEnabled(!busy && !pairing_.isEmpty());
    open_->setEnabled(!busy && server_->state() == QProcess::NotRunning);
    if (serviceButton_) {
        serviceButton_->setEnabled(!busy);
        serviceButton_->setText(serviceWanted_ || server_->state() != QProcess::NotRunning ? QStringLiteral("停止本机发布") : QStringLiteral("启用本机发布"));
    }
    if (settings_) settings_->setEnabled(!busy && server_->state() == QProcess::NotRunning);
    if (addressChoice_) addressChoice_->setEnabled(!busy && server_->state() == QProcess::NotRunning);
    if (port_) port_->setEnabled(!busy && server_->state() == QProcess::NotRunning);
}

QString MobileConnectionDialog::serviceScript() const {
    const auto packaged = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("mobile_service/scan_service.py"));
    if (QFileInfo(packaged).isFile()) return packaged;
    QDir root(QCoreApplication::applicationDirPath());
    for (int level = 0; level < 9; ++level) {
        const auto script = root.filePath(QStringLiteral("applications/mobile_companion/service/scan_service.py"));
        if (QFileInfo(script).isFile()) return script;
        if (!root.cdUp()) break;
    }
    const auto installed = QDir::homePath() + QStringLiteral("/scan-companion-service/ScanCompanion-Service/service/scan_service.py");
    return QFileInfo(installed).isFile() ? installed : QString();
}

QString MobileConnectionDialog::pythonProgram() const {
    if (!resolvedPython_.isEmpty() && QFileInfo(resolvedPython_).isFile()) return resolvedPython_;
    const auto selected = python_ ? python_->text().trimmed() : QString();
    if (selected.isEmpty()) return findPython();
    return QFileInfo(selected).isFile() ? selected : QStandardPaths::findExecutable(selected);
}
QStringList MobileConnectionDialog::pythonArguments() const {
    return QFileInfo(pythonProgram()).completeBaseName().compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0
        ? QStringList{QStringLiteral("-3")} : QStringList{};
}
QString MobileConnectionDialog::opensslProgram() const {
    const auto selected = openssl_ ? openssl_->text().trimmed() : QString();
    if (!selected.isEmpty()) return QFileInfo(selected).isFile() ? selected : QStandardPaths::findExecutable(selected);
    const auto found = QStandardPaths::findExecutable(QStringLiteral("openssl"));
    if (!found.isEmpty()) return found;
    for (const auto& root : {QFileInfo(pythonProgram()).absolutePath(), QFileInfo(QStandardPaths::findExecutable(QStringLiteral("git"))).absolutePath()}) {
        for (const auto& relative : {QStringLiteral("Library/bin/openssl.exe"), QStringLiteral("../usr/bin/openssl.exe")}) {
            const auto candidate = QDir(root).filePath(relative);
            if (QFileInfo(candidate).isFile()) return QDir::cleanPath(candidate);
        }
    }
    return {};
}

void MobileConnectionDialog::runCommand(const QStringList& arguments) {
    auto args = pythonArguments();
    args << serviceScript() << QStringLiteral("--store") << store_;
    args.append(arguments);
    process_->start(pythonProgram(), args);
    updateAvailability();
}

void MobileConnectionDialog::startLocalService() {
    if (isPublishing()) return;
    if (server_->state() != QProcess::NotRunning)return;
    serviceWanted_=true;
    if (serviceScript().isEmpty() || pythonProgram().isEmpty()) {
        serviceWanted_=false;updateAvailability();
        status_->setText(QStringLiteral("请在本机服务设置中选择 Python 3.10+，并确认程序旁的 mobile_service 文件夹完整。")); return;
    }
    if (QFileInfo(pythonProgram()).completeBaseName().compare(QStringLiteral("py"), Qt::CaseInsensitive) == 0) {
        // Own the actual interpreter process, not a launcher which could leave
        // an orphan HTTPS server after the GUI exits.
        operation_ = Operation::ResolvePython;
        process_->start(pythonProgram(), {QStringLiteral("-3"), QStringLiteral("-c"), QStringLiteral("import sys; print(sys.executable)")});
        updateAvailability(); status_->setText(QStringLiteral("正在查找本机 Python 解释器…")); return;
    }
    refreshNetworkAddresses(false);
    if (addressChoice_->currentData().toString().isEmpty()) {
        status_->setText(QStringLiteral("未找到可用的本机 IPv4 地址。连接与手机相同的网络后会自动恢复，无需重启程序。"));updateAvailability();return;
    }
    QSettings preferences(QSettings::defaultFormat(),QSettings::UserScope,QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
    preferences.beginGroup(QStringLiteral("mobilePublish"));
    preferences.setValue(QStringLiteral("python"), python_->text()); preferences.setValue(QStringLiteral("openssl"), openssl_->text());
    preferences.setValue(QStringLiteral("address"), addressChoice_->currentData()); preferences.setValue(QStringLiteral("port"), port_->value());
    preferences.setValue(QStringLiteral("interface"), addressChoice_->currentData(Qt::UserRole+1));
    const auto address = QStringLiteral("https://%1:%2").arg(addressChoice_->currentData().toString()).arg(port_->value());
    if (QFileInfo(QDir(store_).filePath(QStringLiteral("config.json"))).isFile()) {
        operation_ = Operation::Pair; runCommand({QStringLiteral("pairing"), QStringLiteral("--address"), address});
    } else {
        const auto openssl = opensslProgram();
        if (openssl.isEmpty()) { serviceWanted_=false;updateAvailability();status_->setText(QStringLiteral("首次启用需要 OpenSSL 生成本机身份，请在本机服务设置中选择 OpenSSL 程序。")); return; }
        operation_ = Operation::Initialize;
        runCommand({QStringLiteral("init"), QStringLiteral("--openssl"), openssl, QStringLiteral("--name"),
#ifdef Q_OS_WIN
            QStringLiteral("Windows 扫描工作站")});
#else
            QStringLiteral("Jetson 扫描工作站")});
#endif
    }
    status_->setText(QStringLiteral("正在准备本机连接信息…"));
}

void MobileConnectionDialog::startServer() {
    refreshNetworkAddresses(false);
    serverAddress_=addressChoice_->currentData().toString();
    if(serverAddress_.isEmpty())return;
    if(pairing_.isEmpty()) {
        operation_=Operation::Pair;runCommand({QStringLiteral("pairing"),QStringLiteral("--address"),QStringLiteral("https://%1:%2").arg(serverAddress_).arg(port_->value())});return;
    }
    auto args = pythonArguments(); args << serviceScript() << QStringLiteral("--store") << store_ << QStringLiteral("serve")
        << QStringLiteral("--bind") << serverAddress_ << QStringLiteral("--port") << QString::number(port_->value());
    serverOutput_.clear(); server_->start(pythonProgram(), args); updateAvailability();
    status_->setText(QStringLiteral("正在启动本机发布，请稍候…"));
}

void MobileConnectionDialog::publishModel(bool mesh, bool latest) {
    if (isPublishing()) return;
    if (pythonProgram().isEmpty() || serviceScript().isEmpty()) {
        status_->setText(QStringLiteral("请先配置 Python 和模型发布服务。")); return;
    }
    if (!localIdentity_) return;
    if (!serving_) return;
    QString source, origin, name;
    if (latest) {
        if (mesh) {
            if (!meshReady_ || !meshSource_) { updateAvailability(); return; }
            try { source = meshSource_(); }
            catch (const std::exception& error) { status_->setText(QStringLiteral("本次网格准备失败：") + QString::fromLocal8Bit(error.what())); return; }
            origin = QStringLiteral("本次网格化模型"); name = meshName_;
        } else {
            source = cloud_; origin = QStringLiteral("本次重建点云"); name = QFileInfo(source).completeBaseName();
        }
    } else {
        source = QFileDialog::getOpenFileName(this, mesh ? QStringLiteral("选择本地已完成的网格模型") : QStringLiteral("选择本地已完成的点云"),
            QDir::homePath(), mesh ? QStringLiteral("三角网格 (*.ply *.stl)") : pointCloudOpenFilter());
        origin = mesh ? QStringLiteral("手动选择的本地网格") : QStringLiteral("手动选择的本地点云"); name = QFileInfo(source).completeBaseName();
    }
    if (source.isEmpty()) return;
    publishFile(source, mesh, origin, name);
}

void MobileConnectionDialog::publishFile(const QString& source, bool mesh, const QString& origin, const QString& name) {
    if (!QFileInfo(source).isFile()) { status_->setText(QStringLiteral("文件已不存在，请重新生成或选择。")); updateAvailability(); return; }
    QMessageBox confirmation(QMessageBox::Question, QStringLiteral("发布到手机？"),
        QStringLiteral("来源：%1\n模型：%2\n\n请确认文件已完成保存。发布会创建副本，源文件保留；手机刷新后接收。").arg(origin, name),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    if(!mesh && QFileInfo(source).suffix().compare(QStringLiteral("ply"),Qt::CaseInsensitive)!=0)
        confirmation.setInformativeText(QStringLiteral("将保留完整坐标和 RGB，转换为兼容手机的 PLY 副本；本地原文件保留。"));
    confirmation.setTextFormat(Qt::PlainText); confirmation.setDefaultButton(QMessageBox::Cancel);
    if (confirmation.exec() != QMessageBox::Yes) return;
    auto arguments = QStringList{QStringLiteral("publish"), source, QStringLiteral("--name"), name, QStringLiteral("--result-type"),
        mesh ? QStringLiteral("mesh") : QStringLiteral("other"), QStringLiteral("--completed")};
    arguments << QStringLiteral("--expected-kind") << (mesh ? QStringLiteral("mesh") : QStringLiteral("point_cloud"));
    publishedOrigin_ = origin;
    if(!mesh && QFileInfo(source).suffix().compare(QStringLiteral("ply"),Qt::CaseInsensitive)!=0) {
        if(!cloudConverter_) { status_->setText(QStringLiteral("当前程序没有点云转换功能，请先导出为 PLY。")); return; }
        preparedCloud_=QSharedPointer<QTemporaryDir>::create();
        if(!preparedCloud_->isValid()) { status_->setText(QStringLiteral("无法创建点云发布临时目录。")); return; }
        const auto staging=preparedCloud_; const auto destination=staging->filePath(QStringLiteral("point-cloud.ply"));
        const auto convert=cloudConverter_; arguments[1]=destination;
        auto* watcher=new QFutureWatcher<QString>(this);
        operation_=Operation::PrepareCloud; status_->setText(QStringLiteral("正在准备兼容手机的点云副本，请稍候…")); updateAvailability();
        connect(watcher,&QFutureWatcher<QString>::finished,this,[this,watcher,arguments] {
            const auto error=watcher->result(); watcher->deleteLater();
            if(!error.isEmpty() || !serving_) {
                operation_=Operation::None; preparedCloud_.reset();
                status_->setText(error.isEmpty() ? QStringLiteral("本机服务已停止，请重新启用后发布。") : QStringLiteral("点云准备失败：")+error);
                updateAvailability(); return;
            }
            operation_=Operation::Publish; runCommand(arguments);
            status_->setText(QStringLiteral("正在发布点云，生成手机预览并保留完整原件…"));
        });
        watcher->setFuture(QtConcurrent::run([convert,source,destination,staging] {
            try {
                // Convert an immutable copy, retaining the existing publication
                // guarantee that an input changed during capture is rejected.
                const QFileInfo before(source); const auto size=before.size(); const auto modified=before.lastModified();
                const auto snapshot=staging->filePath(QStringLiteral("source.")+before.suffix().toLower());
                if(!QFile::copy(source,snapshot)) throw std::runtime_error("Cannot capture source point cloud");
                const QFileInfo after(source);
                if(after.size()!=size || after.lastModified()!=modified) throw std::runtime_error("Source changed while preparing publication; retry after saving completes");
                convert(snapshot,destination); return QString();
            }
            catch(const std::exception& error) { return QString::fromUtf8(error.what()); }
        }));
        return;
    }
    operation_ = Operation::Publish; runCommand(arguments);
    status_->setText(QStringLiteral("正在发布%1，生成手机预览并保留完整原件…").arg(origin));
}

