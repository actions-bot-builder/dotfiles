#include "common-qt/desktop_entry.h"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QProcess>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>

namespace CommonUi::DesktopEntry {

namespace {

QString desktopIdForFile(const QString &root, const QString &filePath) {
  QString relative = QDir(root).relativeFilePath(filePath);
  if (relative.startsWith(QStringLiteral("../")) || relative == QLatin1String("..")) {
    return {};
  }
  relative.replace(QLatin1Char('/'), QLatin1Char('-'));
  return relative;
}

bool supportsMimeTypes(const QStringList &declared, const QMimeType &mime) {
  if (!mime.isValid()) {
    return false;
  }
  QStringList fileTypes{mime.name()};
  fileTypes.append(mime.parentMimeTypes());
  fileTypes.removeDuplicates();

  for (const QString &rawType : declared) {
    const QString type = rawType.trimmed();
    if (type.isEmpty()) {
      continue;
    }
    if (fileTypes.contains(type)) {
      return true;
    }
    if (type.endsWith(QStringLiteral("/*"))) {
      const QString family = type.left(type.size() - 1);
      if (std::any_of(fileTypes.cbegin(), fileTypes.cend(),
                      [&family](const QString &fileType) { return fileType.startsWith(family); })) {
        return true;
      }
    }
  }
  return false;
}

} // namespace

std::optional<Application> read(const QString &desktopFile, const QString &desktopId) {
  QSettings settings(desktopFile, QSettings::IniFormat);
  settings.beginGroup(QStringLiteral("Desktop Entry"));
  const QString type = settings.value(QStringLiteral("Type")).toString();
  const bool hidden = settings.value(QStringLiteral("Hidden")).toBool();
  const bool noDisplay = settings.value(QStringLiteral("NoDisplay")).toBool();
  const QString name = settings.value(QStringLiteral("Name")).toString().trimmed();
  const QString command = settings.value(QStringLiteral("Exec")).toString().trimmed();
  if (type != QLatin1String("Application") || hidden || name.isEmpty() || command.isEmpty()) {
    return std::nullopt;
  }

  Application application;
  application.desktopId = desktopId.isEmpty() ? QFileInfo(desktopFile).fileName() : desktopId;
  application.desktopFile = desktopFile;
  application.name = name;
  application.icon = settings.value(QStringLiteral("Icon")).toString().trimmed();
  application.command = command;
  application.tryExec = settings.value(QStringLiteral("TryExec")).toString().trimmed();
  application.noDisplay = noDisplay;
  application.terminal = settings.value(QStringLiteral("Terminal")).toBool();
  application.mimeTypes = settings.value(QStringLiteral("MimeType"))
                              .toString()
                              .split(QLatin1Char(';'), Qt::SkipEmptyParts);
  for (QString &mimeType : application.mimeTypes) {
    mimeType = mimeType.trimmed();
  }
  application.mimeTypes.removeAll(QString());
  return application;
}

QList<Application> applications(const QStringList &directories, bool includeNoDisplay) {
  QList<Application> entries;
  QSet<QString> seenIds;

  for (const QString &root : directories) {
    if (!QDir(root).exists()) {
      continue;
    }
    QDirIterator iterator(root, {QStringLiteral("*.desktop")}, QDir::Files,
                          QDirIterator::Subdirectories);
    while (iterator.hasNext()) {
      const QString file = iterator.next();
      const QString desktopId = desktopIdForFile(root, file);
      if (desktopId.isEmpty() || seenIds.contains(desktopId)) {
        continue;
      }
      // Mark the ID seen before parsing: a hidden or invalid user entry still
      // masks the system copy at lower precedence.
      seenIds.insert(desktopId);
      const std::optional<Application> application = read(file, desktopId);
      if (!application || (application->noDisplay && !includeNoDisplay)) {
        continue;
      }
      entries.append(*application);
    }
  }
  return entries;
}

bool supportsMime(const Application &application, const QMimeType &mime) {
  return supportsMimeTypes(application.mimeTypes, mime);
}

bool executableAvailable(const Application &application) {
  return application.tryExec.isEmpty() ||
         !QStandardPaths::findExecutable(application.tryExec).isEmpty();
}

QList<Application> applicationsForMime(const QStringList &directories, const QMimeType &mime) {
  QList<Application> matches;
  for (const Application &application : applications(directories)) {
    if (executableAvailable(application) && supportsMime(application, mime)) {
      matches.append(application);
    }
  }
  std::sort(matches.begin(), matches.end(), [](const Application &left, const Application &right) {
    const int byName = QString::localeAwareCompare(left.name, right.name);
    return byName == 0 ? left.desktopId < right.desktopId : byName < 0;
  });
  return matches;
}

bool makeInvocation(const Application &application, const QString &path,
                    Invocation *invocation) {
  if (!invocation) {
    return false;
  }
  const QStringList tokens = QProcess::splitCommand(application.command);
  if (tokens.isEmpty() || tokens.first().isEmpty()) {
    return false;
  }

  invocation->program = tokens.first();
  invocation->arguments.clear();
  const QString filePath = QFileInfo(path).absoluteFilePath();
  const QString fileUrl = QUrl::fromLocalFile(filePath).toString();
  for (qsizetype i = 1; i < tokens.size(); ++i) {
    const QString token = tokens.at(i);
    if (token == QLatin1String("%F")) {
      invocation->arguments.append(filePath);
      continue;
    }
    if (token == QLatin1String("%U")) {
      invocation->arguments.append(fileUrl);
      continue;
    }
    if (token == QLatin1String("%i")) {
      if (!application.icon.isEmpty()) {
        invocation->arguments << QStringLiteral("--icon") << application.icon;
      }
      continue;
    }
    if (token == QLatin1String("%d") || token == QLatin1String("%D") ||
        token == QLatin1String("%n") || token == QLatin1String("%N") ||
        token == QLatin1String("%v") || token == QLatin1String("%m")) {
      continue;
    }

    QString expanded;
    for (qsizetype j = 0; j < token.size(); ++j) {
      if (token.at(j) != QLatin1Char('%')) {
        expanded += token.at(j);
        continue;
      }
      if (++j >= token.size()) {
        return false;
      }
      switch (token.at(j).unicode()) {
      case 'f':
      case 'F':
        expanded += filePath;
        break;
      case 'u':
      case 'U':
        expanded += fileUrl;
        break;
      case 'c':
        expanded += application.name;
        break;
      case 'k':
        expanded += application.desktopFile;
        break;
      case '%':
        expanded += QLatin1Char('%');
        break;
      default:
        return false;
      }
    }
    invocation->arguments.append(expanded);
  }

  const QString resolvedProgram = QFileInfo(invocation->program).isAbsolute()
                                      ? invocation->program
                                      : QStandardPaths::findExecutable(invocation->program);
  if (resolvedProgram.isEmpty()) {
    return false;
  }
  invocation->program = resolvedProgram;
  return true;
}

}
