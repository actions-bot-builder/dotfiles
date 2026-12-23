#include "debuglog.h"
#include "project/session_store.h"
#include "ui/mainwindow.h"

#include <common-qt/heap_footprint.h>
#include <common-qt/ui.h>

#include <QApplication>
#include <QCommandLineParser>
#include <clocale>

int main(int argc, char *argv[]) {
  std::setlocale(LC_NUMERIC, "C");
  CommonUi::limitHeapArenas();

  QApplication app(argc, argv);

  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("Non-destructive Qt6 Audio Editor"));
  parser.addHelpOption();
  parser.addVersionOption();
  QCommandLineOption debugOption(
      {QStringLiteral("d"), QStringLiteral("debug")},
      QStringLiteral("Print debug logs to stderr (session, project and command tracing)."));
  parser.addOption(debugOption);
  parser.addPositionalArgument(QStringLiteral("files"),
                               QStringLiteral("Audio files to open or append as clips."),
                               QStringLiteral("[files...]"));
  parser.process(app);

  if (parser.isSet(debugOption)) {
    enableDebugLogging();
  }
  qCDebug(lcAudioEditor) << "audioeditor starting; session root"
                         << SessionStore::defaultRootDirectory();

  const QStringList startupFiles =
      CommonUi::localFilePathsFromArguments(parser.positionalArguments());
  const QString payload =
      startupFiles.isEmpty() ? QString() : CommonUi::encodeFilePaths(startupFiles);

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("audioeditor");
  options.iconName = QStringLiteral("audioeditor");
  options.makeWindow = []() { return new MainWindow(); };
  options.startupPayload = payload;
  options.onStartup = [](QWidget *window, const QString &received) {
    auto *mainWindow = static_cast<MainWindow *>(window);
    const QStringList files = CommonUi::decodeFilePaths(received);
    if (!files.isEmpty()) {
      mainWindow->openOrAppendFiles(files);
    }
  };

  return CommonUi::runMultiWindowApp(app, options);
}
