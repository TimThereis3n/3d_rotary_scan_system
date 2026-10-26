#include "main_window.h"

#include <QApplication>
#include <QIcon>
#include <QTimer>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setApplicationName("Structured Light 3D Scanner");
    QApplication::setOrganizationName("3D Rotate Reconstruction");
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/GUI.ico")));
#ifdef Q_OS_LINUX
    QGuiApplication::setDesktopFileName(QStringLiteral("org.3drr.Scanner"));
#endif

    MainWindow window;
    window.show();
    // Headless startup/shutdown smoke check; no device connection or motion.
    if (app.arguments().contains(QStringLiteral("--smoke-test")))
        QTimer::singleShot(1000, &window, &QWidget::close);
    return app.exec();
}
