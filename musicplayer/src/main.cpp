// Parse local paths before opening the window so a running player can receive
// the same command-line files through the single-instance handoff.
#include "ui/mainwindow.h"
#include "musicplayer_version.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QLoggingCategory>
#include <clocale>
#include <common-qt/ui.h>
#include <common-qt/heap_footprint.h>

int main(int argc, char *argv[]) {
  // Required by libmpv for numeric operations and float property parsing
  std::setlocale(LC_NUMERIC, "C");

  // mpv, the network stack and the thumbnail pool all get threads before the
  // window exists; every one of them would otherwise grow a heap of its own.
  CommonUi::limitHeapArenas();

  QApplication app(argc, argv);
  app.setApplicationVersion(QStringLiteral(MUSICPLAYER_VERSION));

  QCommandLineParser parser;
  parser.setApplicationDescription("Native Qt6 Music Player & Library");
  parser.addHelpOption();
  parser.addVersionOption();
  const QCommandLineOption debugOption({QStringLiteral("d"), QStringLiteral("debug")},
                                       QStringLiteral("Enable network and updater logs."));
  parser.addOption(debugOption);
  const QCommandLineOption minimizedOption(
      QStringLiteral("minimized"),
      QStringLiteral("Start the player window minimized."));
  parser.addOption(minimizedOption);
  const QCommandLineOption playOption(
      QStringLiteral("play"),
      QStringLiteral("Start playback after the player has initialized."));
  parser.addOption(playOption);
  parser.addPositionalArgument("files", "Songs to play from the library or a transient list.",
                               "[files...]");
  parser.process(app);

  const QString debugEnabled = parser.isSet(debugOption) ? QStringLiteral("true")
                                                          : QStringLiteral("false");
  QLoggingCategory::setFilterRules(
      QStringLiteral("commonui.network.debug=%1\ndotfiles.update.debug=%1").arg(debugEnabled));

  const QStringList startupFiles =
      CommonUi::localFilePathsFromArguments(parser.positionalArguments());
  const QString payload =
      startupFiles.isEmpty() ? QString() : CommonUi::encodeFilePaths(startupFiles);
  const bool startPlayback = parser.isSet(playOption);
  const bool startMinimized = parser.isSet(minimizedOption) || startPlayback;
  const QString minimizedPayload = startPlayback
      ? QStringLiteral("musicplayer-action:play-minimized")
      : QStringLiteral("musicplayer-action:minimized");
  const QString handoverPayload = (startMinimized || startPlayback) ? minimizedPayload : payload;
  const QString startupPayload = startPlayback ? minimizedPayload : payload;

  const auto openFiles = [](QWidget *window, const QString &received) {
    auto *mainWindow = static_cast<MainWindow *>(window);
    if (received == QStringLiteral("musicplayer-action:play-minimized")) {
      mainWindow->togglePlayPause();
      return;
    }
    if (received == QStringLiteral("musicplayer-action:minimized")) {
      return;
    }
    const QStringList files = CommonUi::decodeFilePaths(received);
    if (!files.isEmpty()) {
      mainWindow->openFilesFromFileManager(files);
    }
    CommonUi::SingleInstance::activateWindow(window);
  };

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("musicplayer");
  // Tests and parallel sessions can isolate the local handoff socket without
  // changing the application id MPRIS and the desktop files use.
  options.socketId = qEnvironmentVariable("MUSICPLAYER_SOCKET_ID");
  options.iconName = QStringLiteral("musicplayer");
  options.handoverPayload = handoverPayload;
  options.makeWindow = [startMinimized] {
    auto *window = new MainWindow();
    if (startMinimized) {
      // Set the minimized state before CommonQt's first show() so Plasma never
      // maps a normal window for a frame before minimizing it.
      window->prepareMinimizedStartup();
    }
    return window;
  };
  options.onActivate = openFiles;
  options.startupPayload = startupPayload;
  options.onStartup = [startPlayback](QWidget *window, const QString &received) {
    auto *mainWindow = static_cast<MainWindow *>(window);
    if (received != QStringLiteral("musicplayer-action:play-minimized")) {
      mainWindow->openFilesFromFileManager(CommonUi::decodeFilePaths(received));
    }
    if (startPlayback) {
      mainWindow->togglePlayPause();
    }
  };
  // SIGTERM/SIGINT/SIGHUP (e.g. `make install` stopping the running app) is an
  // interrupted session, not a clean exit: keep the recovery checkpoint so the
  // next launch restores playlist, search, A-B loop and position.
  options.flushPendingSaves = [](QWidget *window) {
    static_cast<MainWindow *>(window)->prepareForSignalExit();
  };

  return CommonUi::runSingleInstanceApp(app, options);
}
