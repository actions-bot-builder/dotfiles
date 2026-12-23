#include "mainwindow.h"

#include <QApplication>
#include <common-qt/app_bootstrap.h>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("cliphist-gui");
  options.iconName = QStringLiteral("cliphist-gui");
  options.applyBrandingFont = true;
  options.makeWindow = [] { return new ClipHistBrowser(); };
  options.onActivate = [](QWidget *window, const QString &) {
    static_cast<ClipHistBrowser *>(window)->activateExisting();
  };

  return CommonUi::runSingleInstanceApp(app, options);
}
