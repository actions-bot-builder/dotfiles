#pragma once

#include <QString>
#include <QStringList>

namespace CommonUi::DesktopLaunch {

struct TerminalInvocation {
  QString program;
  QStringList arguments;
};

/// Terminals to try in preference order, with $TERMINAL first when set.
QStringList terminalCandidates();

/// Builds the invocation that opens `program` in `workingDirectory` and runs
/// `command` through `sh -c` when non-empty.
TerminalInvocation terminalInvocation(const QString &program,
                                      const QString &workingDirectory,
                                      const QString &command);

/// Selects `absolutePath` through org.freedesktop.FileManager1. False when
/// the session has no compatible file manager.
bool selectInFileManager(const QString &absolutePath, int timeoutMs = 2000);

/// Quotes one value for POSIX shells: single quotes, with internal single
/// quotes expressed as `'\''`.
QString shellQuote(const QString &value);

}
