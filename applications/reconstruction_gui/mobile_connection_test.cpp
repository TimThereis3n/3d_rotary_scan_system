#include "mobile_connection_dialog.h"
#include "point_cloud_data.h"
#include "host_progress.h"
#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>
#include <QComboBox>
#include <QElapsedTimer>
#include <QSettings>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QThread>
#include <QFileDialog>
#include <QMessageBox>
#include <QTimer>
#include <iostream>
#include <cstdlib>

int main(int argc, char** argv) {
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() == QStringLiteral("offscreen"))
        QFontDatabase::addApplicationFont(qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts/msyh.ttc"));
#endif
    QTemporaryDir temporary;
    const auto nativePreferences=[] {
        QSettings settings(QSettings::NativeFormat,QSettings::UserScope,QStringLiteral("3D Rotate Reconstruction"),QStringLiteral("Scanner GUI"));
        settings.beginGroup(QStringLiteral("mobilePublish"));QVariantMap result;
        for(const auto& key:settings.allKeys())result.insert(key,settings.value(key));
        return result;
    };
    const auto nativeBefore=nativePreferences();
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,temporary.path());
    const auto write = [&](const QString& name, const QByteArray& bytes) {
        QFile file(temporary.filePath(name));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    const auto check = [](bool condition, const char* message) {
        if (!condition) { std::cerr << message << '\n'; std::exit(1); }
    };
    const bool networkSmoke=argc==2 && QString::fromLocal8Bit(argv[1])==QStringLiteral("--network-smoke");
    const bool serviceSmoke=networkSmoke || (argc==2 && QString::fromLocal8Bit(argv[1])==QStringLiteral("--service-smoke"));
    QList<MobilePublishAddress> testAddresses{{QStringLiteral("Test loopback"),QStringLiteral("127.0.0.1"),QStringLiteral("fixture-wlan"),true}};
    MobileConnectionDialog dialog(nullptr, temporary.path(),serviceSmoke ? std::function<QList<MobilePublishAddress>()>([&]{return testAddresses;}) : std::function<QList<MobilePublishAddress>()>{});
    auto* publish = dialog.findChild<QPushButton*>(QStringLiteral("publishMobileModel"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("mobileConnectionStatus"));
    check(publish && !publish->isEnabled(), "Unconfigured service must not publish");
    check(status && status->text().contains(QStringLiteral("启用本机发布")), "Missing setup needs an actionable explanation");
    auto* service=dialog.findChild<QPushButton*>(QStringLiteral("mobileServiceButton"));
    check(service && service->isEnabled(),"Service controls exist on this platform");
    if(serviceSmoke) {
        auto* addresses=dialog.findChild<QComboBox*>(QStringLiteral("mobileAddressCombo"));
        auto* port=dialog.findChild<QSpinBox*>(QStringLiteral("mobilePortSpin"));
        QTcpServer available;check(available.listen(QHostAddress::LocalHost,0),"Reserve loopback test port");
        const auto testPort=available.serverPort();available.close();
        port->setValue(testPort);
        const auto waitFor=[&](const std::function<bool()>& condition) {
            QElapsedTimer timer;timer.start();
            while(!condition() && timer.elapsed()<20000) { app.processEvents();QThread::msleep(10); }
            check(condition(),"Local service start/stop timed out");
        };
        service->click();waitFor([&]{return publish->isEnabled();});
        HostProgress progress;progress.begin(QStringLiteral("测试重建"),QStringLiteral("reconstructing"));progress.updateCounts(12,24,13);
        dialog.setHostProgress(progress.snapshot());
        QFile progressFile(temporary.filePath(QStringLiteral("host_status.json")));
        check(progressFile.open(QIODevice::ReadOnly),"Managed service persists read-only GUI progress");
        const auto progressValue=QJsonDocument::fromJson(progressFile.readAll()).object();progressFile.close();
        check(progressValue.value(QStringLiteral("state"))==QStringLiteral("running") && progressValue.value(QStringLiteral("progress_percent")).toInt()==50,"Published progress reflects real counts");
        check(progressValue.value(QStringLiteral("stages")).toObject().value(QStringLiteral("reconstructing")).toObject().value(QStringLiteral("percent")).toInt()==50,"Published progress includes stage breakdown");
        check(!dialog.findChild<QLabel*>(QStringLiteral("mobilePairingCode"))->pixmap().isNull(),"Bundled QR generated and loaded");
        const QByteArray sourceBytes("1 2 3 255 0 0\n-4 5.5 6 0 255 0\n");
        check(write(QStringLiteral("input.asc"),sourceBytes),"Write ASC publication fixture");
        const auto source=temporary.filePath(QStringLiteral("input.asc"));
        dialog.setCloudConverter([](const QString& input,const QString& output) { savePointCloud(output,loadPointCloud(input)); });
        QTimer modal;
        QObject::connect(&modal,&QTimer::timeout,[&] {
            if(auto* picker=qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                picker->selectFile(source); QMetaObject::invokeMethod(picker,"accept",Qt::QueuedConnection);
            } else if(auto* confirmation=qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                confirmation->done(QMessageBox::Yes);
            }
        });
        modal.start(10); publish->click(); modal.stop();
        waitFor([&]{return !dialog.isPublishing();});
        check(status->text().contains(QStringLiteral("已发布")),"ASC prepares asynchronously and publishes successfully");
        const QDir models(temporary.filePath(QStringLiteral("models")));
        const auto entries=models.entryList(QDir::Dirs|QDir::NoDotAndDotDot);
        check(entries.size()==1,"Exactly one immutable model published");
        const auto snapshot=loadPointCloud(models.filePath(entries[0]+QStringLiteral("/original.ply")));
        const auto original=loadPointCloud(source);
        check(snapshot.points==original.points && snapshot.colors==original.colors,"Phone-compatible publication preserves every ASC coordinate and RGB");
        QFile sourceFile(source);check(sourceFile.open(QIODevice::ReadOnly) && sourceFile.readAll()==sourceBytes,"Publication preserves source bytes");
        const auto identityHash=[&] {
            QByteArray contents;
            for(const auto& name:{QStringLiteral("config.json"),QStringLiteral("cert.pem"),QStringLiteral("key.pem")}) {
                QFile file(temporary.filePath(name));check(file.open(QIODevice::ReadOnly),"Read test identity");contents+=file.readAll();
            }
            return QCryptographicHash::hash(contents,QCryptographicHash::Sha256);
        };
        const auto before=identityHash();
        if(networkSmoke) {
            const auto pairing=[&] {QFile file(temporary.filePath(QStringLiteral("device.scanpair")));check(file.open(QIODevice::ReadOnly),"Read test pairing");return QJsonDocument::fromJson(file.readAll()).object();};
            const auto originalPair=pairing();
            testAddresses={{QStringLiteral("Test changed address"),QStringLiteral("127.0.0.2"),QStringLiteral("fixture-wlan"),true}};
            waitFor([&]{return addresses->currentData()==QStringLiteral("127.0.0.2") && publish->isEnabled() && QUrl(pairing().value(QStringLiteral("address")).toString()).host()==QStringLiteral("127.0.0.2");});
            check(before==identityHash(),"IP change preserves device ID/token/certificate/private key");
            check(pairing().value(QStringLiteral("token"))==originalPair.value(QStringLiteral("token")) && pairing().value(QStringLiteral("device_id"))==originalPair.value(QStringLiteral("device_id")),"Re-pairing changes only endpoint");
            QTcpSocket active;active.connectToHost(QHostAddress(QStringLiteral("127.0.0.2")),testPort);check(active.waitForConnected(2000),"Service rebound to the new IP");active.abort();
            QTcpSocket previous;previous.connectToHost(QHostAddress::LocalHost,testPort);check(!previous.waitForConnected(500),"Old IP listener is closed");
            check(!dialog.findChild<QLabel*>(QStringLiteral("mobilePairingCode"))->pixmap().isNull(),"New QR generated");
            testAddresses={{QStringLiteral("Unrelated VPN"),QStringLiteral("127.0.0.9"),QStringLiteral("fixture-vpn"),false}};
            waitFor([&]{return addresses->currentIndex()==-1 && !publish->isEnabled() && !dialog.isPublishing();});
            check(dialog.findChild<QLabel*>(QStringLiteral("mobilePairingCode"))->pixmap().isNull(),"Disconnected selected adapter never shows stale QR or falls back to VPN");
            testAddresses={{QStringLiteral("Test restored network"),QStringLiteral("127.0.0.3"),QStringLiteral("fixture-wlan"),true}};
            waitFor([&]{return publish->isEnabled() && QUrl(pairing().value(QStringLiteral("address")).toString()).host()==QStringLiteral("127.0.0.3");});
            check(before==identityHash() && models.entryList(QDir::Dirs|QDir::NoDotAndDotDot)==entries,"Reconnect preserves identity and published models");
            service->click();waitFor([&]{return !publish->isEnabled() && !dialog.isPublishing();});
            testAddresses={{QStringLiteral("Test idle change"),QStringLiteral("127.0.0.4"),QStringLiteral("fixture-wlan"),true}};
            waitFor([&]{return addresses->currentData()==QStringLiteral("127.0.0.4");});
            check(!publish->isEnabled() && !dialog.isPublishing(),"Manual stop must remain stopped after network changes");
            MobileConnectionDialog reopened(nullptr,temporary.path(),[&]{return testAddresses;});
            check(reopened.findChild<QLabel*>(QStringLiteral("mobilePairingCode"))->pixmap().isNull(),"Opening after an IP change hides the old QR until publishing is enabled");
            check(nativeBefore==nativePreferences(),"Network tests must preserve real GUI native settings");
            std::cout<<"Network IP change/rebind/new QR/disconnect/restore/manual-stop/identity/model/settings preservation passed using isolated loopback fixtures.\n";return 0;
        }
        service->click();waitFor([&]{return !publish->isEnabled() && !dialog.isPublishing();});
        service->click();waitFor([&]{return publish->isEnabled();});
        check(before==identityHash(),"Restart must preserve existing identity");
        service->click();waitFor([&]{return !publish->isEnabled() && !dialog.isPublishing();});
        check(nativeBefore==nativePreferences(),"Service tests must preserve real GUI native settings");
        std::cout<<"Managed service start/QR/ASC publication/restart/stop passed with an isolated loopback identity.\n";return 0;
    }
    const QByteArray cert("synthetic-test-certificate");
    const QString fingerprint = QString::fromLatin1(QCryptographicHash::hash(cert, QCryptographicHash::Sha256).toHex());
    const QString token(43, QLatin1Char('x'));
    QJsonObject value{{QStringLiteral("version"), 1}, {QStringLiteral("address"), QStringLiteral("https://192.0.2.10:8443")},
        {QStringLiteral("name"), QStringLiteral("测试扫描仪")}, {QStringLiteral("device_id"), QStringLiteral("synthetic-device")},
        {QStringLiteral("token"), token}, {QStringLiteral("fingerprint"), fingerprint}};
    const QString path = temporary.filePath(QStringLiteral("device.scanpair"));
    check(write(QStringLiteral("device.scanpair"), QJsonDocument(value).toJson()), "Write fixture");
    check(dialog.loadPairing(path), "Exported pairing file should load without service config");
    check(!publish->isEnabled(), "Imported credentials must not enable publishing on another machine");
    check(write(QStringLiteral("config.json"), QJsonDocument(value).toJson()) &&
        write(QStringLiteral("cert.pem"), "-----BEGIN CERTIFICATE-----\n" + cert.toBase64() + "\n-----END CERTIFICATE-----\n"), "Write identity");
    check(dialog.loadPairing(path), "Existing service identity should load");
    check(!publish->isEnabled(), "Publishing requires explicitly starting the local service");
    for (const auto* label : dialog.findChildren<QLabel*>()) check(!label->text().contains(token), "Credential leaked into visible UI");
    const auto original = QJsonDocument(value).toJson();
    value[QStringLiteral("address")] = QStringLiteral("http://192.0.2.10:8443");
    write(QStringLiteral("device.scanpair"), QJsonDocument(value).toJson());
    check(!dialog.loadPairing(path) && !publish->isEnabled(), "HTTP pairing must be rejected");
    write(QStringLiteral("device.scanpair"), original);
    value[QStringLiteral("token")] = QString(43, QLatin1Char('z'));
    write(QStringLiteral("config.json"), QJsonDocument(value).toJson());
    check(!dialog.loadPairing(path) && !publish->isEnabled(), "Revoked identity must be rejected");
    write(QStringLiteral("device.scanpair"), QByteArray(8193, ' '));
    check(!dialog.loadPairing(path), "Oversized credentials must be rejected");
    check(QFileInfo::exists(path), "Opening the dialog must preserve credentials");
    if (argc == 3 && QString::fromLocal8Bit(argv[1]) == QStringLiteral("--screenshot")) {
        write(QStringLiteral("device.scanpair"), original);
        write(QStringLiteral("config.json"), original);
        check(dialog.loadPairing(path), "Restore synthetic identity for screenshot");
        dialog.resize(1360,900); dialog.show(); app.processEvents();
        check(dialog.grab().save(QString::fromLocal8Bit(argv[2])), "Save synthetic UI screenshot");
    }
    check(nativeBefore==nativePreferences(),"UI tests must preserve real GUI native settings");
    std::cout << "Mobile connection UI checks passed (no devices or network used).\n";
    return 0;
}
