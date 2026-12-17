#include "mainwindow.h"

#include <QApplication>
#include <common-qt/app_bootstrap.h>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("yek-prompt");
  options.iconName = QStringLiteral("yek-prompt");
  options.applyBrandingFont = true;
  options.makeWindow = [] { return new MainWindow(); };
  options.onActivate = [](QWidget *window, const QString &) {
    static_cast<MainWindow *>(window)->activateExisting();
  };

  return CommonUi::runSingleInstanceApp(app, options);
}
