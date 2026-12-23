#include "es_core.h"
#include "mainwindow.h"

#include <QApplication>
#include <common-qt/app_bootstrap.h>

#include <iostream>

namespace {

/// HDD metadata crawls run without a window, so they are handled before Qt starts a GUI.
bool runCliMaintenanceMode(int argc, char *argv[], int *exitCode) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--version" || arg == "-V") {
      std::cout << "everything-search " << es_core_version() << std::endl;
      *exitCode = 0;
      return true;
    }
    if (arg != "--index-hdd") {
      continue;
    }
    std::cout << "Starting Everything Search HDD metadata indexing..." << std::endl;
    char *err = nullptr;
    if (es_index_hdd_without_arena(&err)) {
      std::cout << "HDD index crawl complete." << std::endl;
      *exitCode = 0;
      return true;
    }
    std::cerr << "HDD index crawl failed: " << (err ? err : "unknown error") << std::endl;
    es_string_free(err);
    *exitCode = 1;
    return true;
  }
  return false;
}

} // namespace

int main(int argc, char *argv[]) {
  int maintenanceExitCode = 0;
  if (runCliMaintenanceMode(argc, argv, &maintenanceExitCode)) {
    return maintenanceExitCode;
  }

  QApplication app(argc, argv);

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("everything-search");
  options.iconName = QStringLiteral("everything-search");
  options.makeWindow = [] { return new MainWindow(); };
  options.onActivate = [](QWidget *window, const QString &) {
    static_cast<MainWindow *>(window)->activateExisting();
  };

  // The Rust core owns the index and the file watcher for the whole session.
  es_core_init();
  const int exitCode = CommonUi::runSingleInstanceApp(app, options);
  es_core_shutdown();
  return exitCode;
}
