#include "mainwindow.h"

#include <QApplication>
#include <common-qt/app_bootstrap.h>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("style-debugger");
  options.iconName = QStringLiteral("style-debugger");
  options.makeWindow = [] { return new MainWindow(); };

  return CommonUi::runSingleInstanceApp(app, options);
}
