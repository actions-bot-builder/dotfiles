#include "mainwindow.h"
#include <common-qt/ui.h>

#include <common-qt/widgets.h>
#include <QStandardPaths>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);

    const QString defaultPath =
        QStandardPaths::writableLocation(QStandardPaths::ConfigLocation) + "/kanata/kanata.kbd";

    QCommandLineParser parser;
    parser.setApplicationDescription("Kanata Spanish Layout Viewer");
    parser.addHelpOption();
    parser.addVersionOption();

    QCommandLineOption configOption(QStringList() << "c" << "config",
                                    "Path to kanata.kbd file", "config", defaultPath);
    parser.addOption(configOption);
    parser.process(app);

    QString configPath = parser.value(configOption);
    if (configPath.startsWith("~/")) {
        configPath = QDir::homePath() + configPath.mid(1);
    }

    CommonUi::AppOptions options;
    options.appId = QStringLiteral("kanata-viewer");
    options.iconName = QStringLiteral("kanata-viewer");
    options.makeWindow = [configPath] { return new MainWindow(configPath); };
    options.onActivate = [](QWidget *window, const QString &) {
        static_cast<MainWindow *>(window)->activateExisting();
    };
    return CommonUi::runSingleInstanceApp(app, options);
}
