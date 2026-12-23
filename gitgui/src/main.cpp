#include "gitguiwindow.h"
#include "gitquery.h"

#include <common-qt/ui.h>

#include <common-qt/widgets.h>

int main(int argc, char *argv[]) {
  QApplication app(argc, argv);

  QCommandLineParser parser;
  parser.setApplicationDescription(
      QStringLiteral("Git History File Content & Diff Finder"));
  parser.addHelpOption();
  parser.addVersionOption();
  parser.addPositionalArgument(
      QStringLiteral("target"),
      QStringLiteral("Target git repository path or file pattern to search"));
  parser.addPositionalArgument(
      QStringLiteral("pattern"),
      QStringLiteral("File glob pattern (e.g. **/*osd*.py)"));
  parser.process(app);

  const QStringList args = parser.positionalArguments();
  QString initialRepo;
  QString initialPattern;

  if (!args.isEmpty()) {
    const QString first = args.at(0);
    if (QFileInfo::exists(first) || QDir(first).exists()) {
      initialRepo = first;
      if (args.size() > 1) {
        initialPattern = args.at(1);
      }
    } else {
      initialPattern = first;
    }
  }

  // Launched from a shell inside a repository: open it even without arguments.
  // A pattern-only invocation also searches the current repository.
  if (initialRepo.isEmpty()) {
    initialRepo = GitQuery::findRepositoryRoot(QString());
  }

  const QString payload =
      initialPattern.isEmpty() ? initialRepo : initialPattern;

  CommonUi::AppOptions options;
  options.appId = QStringLiteral("gitgui");
  options.iconName = QStringLiteral("gitgui");
  options.socketId = QStringLiteral("gitgui-singleton");
  options.applyBrandingFont = true;
  options.handoverPayload = payload;
  options.makeWindow = [initialRepo, initialPattern]() -> QWidget * {
    // The tabbed window reopens the repositories of the previous session; on a
    // first launch it opens the cwd (or the argument) and falls back to the
    // repository picker when that is not a repository.
    return new GitGuiWindow(initialRepo, initialPattern);
  };
  options.onActivate = [](QWidget *window, const QString &recPayload) {
    static_cast<GitGuiWindow *>(window)->activateWithPayload(recPayload);
  };
  // SIGTERM/SIGINT/SIGHUP end the event loop without a QCloseEvent, so the
  // buffers still being edited are written to the recovery directory instead of
  // being lost; opening the file again offers them back.
  options.flushPendingSaves = [](QWidget *window) {
    static_cast<GitGuiWindow *>(window)->writeRecoveryDrafts();
  };

  return CommonUi::runSingleInstanceApp(app, options);
}
