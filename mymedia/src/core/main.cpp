#include "core/contractgate.h"
#include "core/ipccommand.h"
#include "core/mainwindow.h"

#include <common-qt/heap_footprint.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <csignal>
#include <signal.h>
#include <unistd.h>

static bool g_debugMode = false;

void customMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg) {
  if (!g_debugMode && (type == QtDebugMsg || type == QtInfoMsg)) {
    return;
  }

  QByteArray localMsg = msg.toLocal8Bit();
  const char *file = context.file ? context.file : "";
  const char *function = context.function ? context.function : "";

  switch (type) {
  case QtDebugMsg:
    fprintf(stderr, "[Debug] %s (%s:%u, %s)\n", localMsg.constData(), file, context.line, function);
    break;
  case QtInfoMsg:
    fprintf(stderr, "[Info] %s\n", localMsg.constData());
    break;
  case QtWarningMsg:
    fprintf(stderr, "[Warning] %s\n", localMsg.constData());
    break;
  case QtCriticalMsg:
    fprintf(stderr, "[Critical] %s\n", localMsg.constData());
    break;
  case QtFatalMsg:
    fprintf(stderr, "[Fatal] %s\n", localMsg.constData());
    break;
  }
}

namespace {

void crashHandler(int sig) {
  static constexpr char message[] = "MyMedia terminated after a fatal signal\n";
  (void)::write(STDERR_FILENO, message, sizeof(message) - 1);
  // The handler was installed with SA_RESETHAND. The signal is blocked until
  // this function returns, so this queues it for delivery with its default
  // disposition and preserves normal core-dump behavior.
  (void)::kill(::getpid(), sig);
}

void installCrashHandlers() {
  struct sigaction action {};
  action.sa_handler = crashHandler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESETHAND;
  for (const int sig : {SIGSEGV, SIGABRT, SIGILL, SIGFPE}) {
    (void)::sigaction(sig, &action, nullptr);
  }
}

} // namespace

int main(int argc, char *argv[]) {
  installCrashHandlers();
  // Keep the process heap in one arena before Qt and the image/network workers
  // spawn threads, so freed scan/import peaks can be returned to the kernel.
  CommonUi::limitHeapArenas(1);

  QApplication app(argc, argv);

  QCommandLineParser parser;
  parser.setApplicationDescription("MyMedia - Watchlist, MPV History & Bookmarks Hub");
  parser.addHelpOption();
  parser.addVersionOption();

  QCommandLineOption debugOption(QStringList() << "d" << "debug",
                                 "Enable regular debug logging output");
  parser.addOption(debugOption);

  QCommandLineOption tabOption(QStringList() << "t" << "tab",
                               "Initial tab to open (watchlist, mpv, bookmarks)", "tab");
  parser.addOption(tabOption);

  QCommandLineOption addImdbOption(QStringList() << "add-imdb",
                                   "Open watchlist Add dialog with prefilled IMDb ID", "imdb_id");
  parser.addOption(addImdbOption);

  QCommandLineOption titleOption(QStringList() << "title", "Suggested title for lookup", "title");
  parser.addOption(titleOption);

  parser.process(app);

  g_debugMode = parser.isSet(debugOption);
  qInstallMessageHandler(customMessageHandler);

  QString requestedTab = parser.value(tabOption);
  const MymediaUrlRequest request = resolveMymediaUrlRequest(
      parser.value(addImdbOption), parser.value(titleOption), parser.positionalArguments());
  const QString addImdb = request.action == MymediaUrlAction::Add ? request.imdbId : QString();
  const QString title = request.action == MymediaUrlAction::Add ? request.title : QString();
  const QString viewImdb = request.action == MymediaUrlAction::View ? request.imdbId : QString();

  QString socketCommand;
  if (!viewImdb.isEmpty()) {
    socketCommand = QString("CMD:VIEW|%1").arg(viewImdb);
  } else if (!addImdb.isEmpty()) {
    socketCommand = QString("CMD:ADD|%1|%2").arg(addImdb, title);
  } else if (!requestedTab.isEmpty()) {
    socketCommand = requestedTab;
  }

  const ContractGate::Options contractOptions = ContractGate::defaultOptions();
  // Fast local checks before the single-instance socket or any shared file is touched.
  // The GitHub release check runs in parallel after the window starts, with writes held
  // until it settles so an outdated client cannot mutate server state.
  if (const ContractGate::Verdict gate = ContractGate::checkLocal(contractOptions);
      gate.blocked) {
    CommonUi::showError(nullptr, QStringLiteral("MyMedia needs to be rebuilt"), gate.reason);
    return 1;
  }

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("mymedia");
  options.iconName = QStringLiteral("television");
  options.applyBrandingFont = true;
  options.handoverPayload = socketCommand;
  options.makeWindow = [requestedTab, addImdb, title, viewImdb, contractOptions] {
    auto *window = new MainWindow(requestedTab, addImdb, title, nullptr, viewImdb);
    window->startRemoteContractCheck(contractOptions);
    return window;
  };
  options.onActivate = [](QWidget *window, const QString &payload) {
    static_cast<MainWindow *>(window)->activateExisting(payload);
  };

  return CommonUi::runSingleInstanceApp(app, options);
}
