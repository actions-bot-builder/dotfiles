#pragma once

#include <QMimeType>
#include <QString>
#include <QStringList>

#include <optional>

namespace CommonUi::DesktopEntry {

/// One installed freedesktop desktop entry parsed from an application file.
struct Application {
  QString desktopId;
  QString desktopFile;
  QString name;
  QString icon;
  /// Raw Exec value; field codes are expanded per target in makeInvocation().
  QString command;
  QString tryExec;
  QStringList mimeTypes;
  bool noDisplay = false;
  bool terminal = false;
};

struct Invocation {
  QString program;
  QStringList arguments;
};

/// Reads one .desktop file. Hidden entries, non-Application entries, and
/// entries without a Name or Exec are rejected; TryExec availability is left
/// to executableAvailable() so callers can apply their own fallback rules.
std::optional<Application> read(const QString &desktopFile,
                                const QString &desktopId = QString());

/// Scans XDG application directories in precedence order, with earlier
/// desktop IDs hiding lower-precedence copies. NoDisplay entries are skipped
/// unless `includeNoDisplay` is set.
QList<Application> applications(const QStringList &directories,
                                bool includeNoDisplay = false);

/// Applications that declare support for `mime` and whose TryExec is present.
QList<Application> applicationsForMime(const QStringList &directories,
                                       const QMimeType &mime);

/// True when any declared MimeType matches `mime` or one of its parents,
/// including `type/*` wildcard declarations.
bool supportsMime(const Application &application, const QMimeType &mime);

/// True when TryExec is empty or names an executable found on PATH.
bool executableAvailable(const Application &application);

/// Expands `application`'s Exec field codes for `path` (a local file path).
/// %f/%F become the absolute path, %u/%U its file URL, %i the icon arguments,
/// %c the entry name, %k the desktop file and %% a literal percent. Unsupported
/// codes reject the invocation.
bool makeInvocation(const Application &application, const QString &path,
                    Invocation *invocation);

}
