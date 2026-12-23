#include "shell_actions_open_with.h"

#include <common-qt/desktop_entry.h>
#include <common-qt/shell_actions.h>

#include <QAction>
#include <QCursor>
#include <QFileInfo>
#include <QIcon>
#include <QMenu>
#include <QMimeDatabase>
#include <QProcess>
#include <QStandardPaths>

namespace CommonUi::ShellActions {

namespace {

void launch(const DesktopEntry::Application &application, const QString &path) {
  DesktopEntry::Invocation invocation;
  if (!DesktopEntry::makeInvocation(application, path, &invocation)) {
    return;
  }
  const QString workingDirectory = QFileInfo(path).absolutePath();

  if (application.terminal) {
    QStringList quoted{shellQuote(invocation.program)};
    for (const QString &argument : invocation.arguments) {
      quoted.append(shellQuote(argument));
    }
    openTerminal(workingDirectory, quoted.join(QLatin1Char(' ')));
    return;
  }

  QProcess::startDetached(invocation.program, invocation.arguments, workingDirectory);
}

}

bool showOpenWithMenu(const QString &path, QWidget *parent) {
  const QFileInfo target(path);
  if (!target.exists()) {
    return false;
  }

  const QList<DesktopEntry::Application> applications = DesktopEntry::applicationsForMime(
      QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation),
      QMimeDatabase().mimeTypeForFile(target));
  if (applications.isEmpty()) {
    return false;
  }

  auto *menu = new QMenu(parent);
  menu->setAttribute(Qt::WA_DeleteOnClose);
  for (const DesktopEntry::Application &application : applications) {
    QAction *action = menu->addAction(QIcon::fromTheme(application.icon), application.name);
    QObject::connect(action, &QAction::triggered, menu,
                     [application, path] { launch(application, path); });
  }
  menu->popup(QCursor::pos());
  return true;
}

}
