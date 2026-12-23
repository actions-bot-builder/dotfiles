#include "common-qt/path_utils.h"

#include <common-qt/prelude.h>

namespace CommonUi::PathUtils {

namespace {

QString expandEnvironmentVariables(QString path) {
  static const QRegularExpression envVarRegex(R"(\$(\w+)|\$\{([^}]+)\})");
  const QProcessEnvironment environment =
      QProcessEnvironment::systemEnvironment();

  QRegularExpressionMatchIterator it = envVarRegex.globalMatch(path);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    QString name = match.captured(1);
    if (name.isEmpty()) {
      name = match.captured(2);
    }
    // An unset variable expands to nothing rather than staying literal, which
    // keeps an accidentally empty variable from producing a fake path.
    path.replace(match.captured(0), environment.value(name, QString()));
  }
  return path;
}

}
QString expandHome(const QString &path) {
  if (path == QLatin1String("~")) {
    return QDir::homePath();
  }
  if (path.startsWith(QLatin1String("~/"))) {
    return QDir::homePath() + path.mid(1);
  }
  return path;
}

QString expandUserPath(const QString &rawPath) {
  QString path = rawPath.trimmed();
  if (path.isEmpty()) {
    return {};
  }

  if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
    const QString local = QUrl(path).toLocalFile();
    if (!local.isEmpty()) {
      path = local;
    }
  }

  return expandHome(path);
}

QString expand(const QString &rawPath) {
  const QString path = expandUserPath(rawPath);
  if (path.isEmpty()) {
    return {};
  }
  return cleanCanonical(expandEnvironmentVariables(path));
}

QString toDisplay(const QString &absolutePath) {
  const QString path = absolutePath.trimmed();
  if (path.isEmpty()) {
    return {};
  }

  const QString home = QDir::homePath();
  if (path == home) {
    return QStringLiteral("~");
  }
  if (path.startsWith(home + QLatin1Char('/'))) {
    return QStringLiteral("~") + path.mid(home.size());
  }
  return path;
}

QString formatBytes(quint64 bytes) {
  constexpr quint64 kKb = 1024;
  constexpr quint64 kMb = kKb * 1024;
  constexpr quint64 kGb = kMb * 1024;

  if (bytes < kKb) {
    return QStringLiteral("%1 B").arg(bytes);
  }
  if (bytes < kMb) {
    return QStringLiteral("%1 KB").arg(QString::number(bytes / 1024.0, 'f', 1));
  }
  if (bytes < kGb) {
    return QStringLiteral("%1 MB")
        .arg(QString::number(bytes / (1024.0 * 1024.0), 'f', 1));
  }
  return QStringLiteral("%1 GB")
      .arg(QString::number(bytes / (1024.0 * 1024.0 * 1024.0), 'f', 2));
}

QString cleanCanonical(const QString &path) {
  if (path.trimmed().isEmpty()) {
    return {};
  }

  const QString cleaned = QDir::cleanPath(path.trimmed());
  if (cleaned.isEmpty()) {
    return {};
  }
  const QFileInfo info(cleaned);
  if (info.exists()) {
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty()) {
      return canonical;
    }
  }
  return cleaned;
}

}