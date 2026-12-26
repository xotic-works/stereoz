#include "app_icon.hpp"
#include "main_window.hpp"

#include <QApplication>
#include <QSettings>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("X.Otic"));
    app.setApplicationName(QStringLiteral("StereOZ"));
    app.setApplicationDisplayName(QStringLiteral("X.Otic : StereOZ"));
    app.setApplicationVersion(QStringLiteral("1.0.0"));
    app.setWindowIcon(stereoz::makeAppIcon());
    QSettings::setDefaultFormat(QSettings::IniFormat);

    const QString initialDir = (argc > 1) ? QString::fromLocal8Bit(argv[1]) : QString();
    stereoz::MainWindow win(initialDir);
    win.show();
    return app.exec();
}
