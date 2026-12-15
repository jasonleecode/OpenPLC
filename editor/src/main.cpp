// 程序入口

#include "app/MainWindow.h"
#include "app/UiLanguage.h"
#include <QApplication>
#include <QIcon>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("TiZi PLC Editor");
    app.setApplicationVersion("0.1.0");
    app.setOrganizationName("TiZiTeam");

    app.setDesktopFileName("org.openplcx.TiZi");
    app.setWindowIcon(QIcon(":/images/tizi.svg"));

    UiLanguage::bind(&app, [] {
        QApplication::setApplicationDisplayName(QCoreApplication::translate("MainWindow", "TiZi PLC Editor"));
    });

    MainWindow window;
    window.show();

    return app.exec();
}
