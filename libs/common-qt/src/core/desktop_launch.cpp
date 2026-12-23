#include "common-qt/desktop_launch.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QFileInfo>
#include <QUrl>

namespace CommonUi::DesktopLaunch {

QStringList terminalCandidates() {
  QStringList candidates;
  const QString preferred =
      qEnvironmentVariable("TERMINAL").trimmed().section(QLatin1Char(' '), 0, 0);
  if (!preferred.isEmpty()) {
    candidates << preferred;
  }
  candidates << QStringLiteral("konsole")
             << QStringLiteral("foot")
             << QStringLiteral("kitty")
             << QStringLiteral("wezterm")
             << QStringLiteral("alacritty")
             << QStringLiteral("gnome-terminal")
             << QStringLiteral("ptyxis")
             << QStringLiteral("xfce4-terminal")
             << QStringLiteral("xterm")
             << QStringLiteral("x-terminal-emulator");
  return candidates;
}

TerminalInvocation terminalInvocation(const QString &program,
                                      const QString &workingDirectory,
                                      const QString &command) {
  const QString baseName = QFileInfo(program).fileName();
  TerminalInvocation terminal{program, {}};

  if (baseName == QLatin1String("konsole")) {
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("--workdir") << workingDirectory;
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("-e") << QStringLiteral("sh") << QStringLiteral("-c")
                         << command;
    }
    return terminal;
  }
  if (baseName == QLatin1String("foot")) {
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("--working-directory=%1").arg(workingDirectory);
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("sh") << QStringLiteral("-c") << command;
    }
    return terminal;
  }
  if (baseName == QLatin1String("kitty")) {
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("-d") << workingDirectory;
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("sh") << QStringLiteral("-c") << command;
    }
    return terminal;
  }
  if (baseName == QLatin1String("wezterm")) {
    terminal.arguments << QStringLiteral("start");
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("--cwd") << workingDirectory;
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("--") << QStringLiteral("sh") << QStringLiteral("-c")
                         << command;
    }
    return terminal;
  }
  if (baseName == QLatin1String("gnome-terminal") || baseName == QLatin1String("ptyxis")) {
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("--working-directory=%1").arg(workingDirectory);
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("--") << QStringLiteral("sh") << QStringLiteral("-c")
                         << command;
    }
    return terminal;
  }
  if (baseName == QLatin1String("xfce4-terminal")) {
    if (!workingDirectory.isEmpty()) {
      terminal.arguments << QStringLiteral("--working-directory=%1").arg(workingDirectory);
    }
    if (!command.isEmpty()) {
      terminal.arguments << QStringLiteral("-x") << QStringLiteral("sh") << QStringLiteral("-c")
                         << command;
    }
    return terminal;
  }

  if (baseName == QLatin1String("alacritty") && !workingDirectory.isEmpty()) {
    terminal.arguments << QStringLiteral("--working-directory") << workingDirectory;
  }
  if (!command.isEmpty()) {
    terminal.arguments << QStringLiteral("-e") << QStringLiteral("sh") << QStringLiteral("-c")
                       << command;
  }
  return terminal;
}

bool selectInFileManager(const QString &absolutePath, int timeoutMs) {
  const QDBusConnection bus = QDBusConnection::sessionBus();
  if (!bus.isConnected()) {
    return false;
  }

  QDBusMessage call = QDBusMessage::createMethodCall(
      QStringLiteral("org.freedesktop.FileManager1"),
      QStringLiteral("/org/freedesktop/FileManager1"),
      QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
  call << QStringList{QUrl::fromLocalFile(absolutePath).toString()} << QString();

  // The file manager answers once it has raised its window, which is what makes
  // the boolean meaningful: no owner for the service means no file manager that
  // can select, and the caller falls back to opening the folder.
  return bus.call(call, QDBus::Block, timeoutMs).type() == QDBusMessage::ReplyMessage;
}

QString shellQuote(const QString &value) {
  QString escaped = value;
  escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
  return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

}
