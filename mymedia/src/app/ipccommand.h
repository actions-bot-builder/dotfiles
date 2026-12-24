#pragma once

#include <QPair>
#include <QString>
#include <QUrl>

// Single-instance URL command payload for opening MyMedia.

enum class MymediaUrlAction { Add, View };

struct MymediaUrlRequest {
  QString imdbId;
  QString title;
  MymediaUrlAction action = MymediaUrlAction::Add;
};

// Parses URLs handed over via the registered x-scheme-handler/mymedia desktop
// entry. The optional `/view` path opens an existing watchlist item; bare URLs
// keep their original Add-dialog behavior. Optional `?title=` supplies the
// suggested title for Add requests.
inline MymediaUrlRequest parseMymediaUrlRequest(const QString &argument) {
  static const QString prefix = QStringLiteral("mymedia:");
  const QString trimmed = argument.trimmed();
  if (!trimmed.startsWith(prefix, Qt::CaseInsensitive)) {
    return {};
  }

  QString path = trimmed.mid(prefix.size());
  if (path.startsWith(QStringLiteral("//"))) {
    path.remove(0, 2);
  }

  const qsizetype fragmentStart = path.indexOf(QLatin1Char('#'));
  if (fragmentStart >= 0) {
    path = path.left(fragmentStart);
  }

  QString query;
  const qsizetype queryStart = path.indexOf(QLatin1Char('?'));
  if (queryStart >= 0) {
    query = path.mid(queryStart + 1);
    path = path.left(queryStart);
  }

  const qsizetype slash = path.indexOf(QLatin1Char('/'));
  QString route;
  if (slash >= 0) {
    route = path.mid(slash + 1);
    path = path.left(slash);
    while (route.endsWith(QLatin1Char('/'))) {
      route.chop(1);
    }
  }

  const QString id = path.trimmed();
  if (id.isEmpty()) {
    return {};
  }

  MymediaUrlRequest request;
  request.imdbId = id;
  request.action = route.compare(QStringLiteral("view"), Qt::CaseInsensitive) == 0
                       ? MymediaUrlAction::View
                       : MymediaUrlAction::Add;
  for (const QString &pair : query.split(QLatin1Char('&'), Qt::SkipEmptyParts)) {
    const qsizetype equals = pair.indexOf(QLatin1Char('='));
    if (equals <= 0 ||
        pair.left(equals).compare(QStringLiteral("title"), Qt::CaseInsensitive) != 0) {
      continue;
    }
    request.title = QUrl::fromPercentEncoding(pair.mid(equals + 1).toUtf8()).trimmed();
    break;
  }

  return request;
}

// Backward-compatible pair parser used by existing Add request code/tests.
inline QPair<QString, QString> parseMymediaUrl(const QString &argument) {
  const MymediaUrlRequest request = parseMymediaUrlRequest(argument);
  return {request.imdbId, request.title};
}

inline MymediaUrlRequest resolveMymediaUrlRequest(const QString &addImdbOption,
                                                  const QString &titleOption,
                                                  const QStringList &positionalArguments) {
  if (!addImdbOption.isEmpty()) {
    return {addImdbOption, titleOption, MymediaUrlAction::Add};
  }

  for (const QString &argument : positionalArguments) {
    MymediaUrlRequest request = parseMymediaUrlRequest(argument);
    if (request.imdbId.isEmpty()) {
      continue;
    }
    if (request.action == MymediaUrlAction::Add && !titleOption.isEmpty()) {
      request.title = titleOption;
    }
    return request;
  }

  return {{}, titleOption, MymediaUrlAction::Add};
}

// Resolves the launch-time add request: --add-imdb/--title win, otherwise the
// first mymedia:// URL among the positional arguments (the desktop entry's
// handover path for browser links).
inline QPair<QString, QString> resolveAddRequest(const QString &addImdbOption,
                                                 const QString &titleOption,
                                                 const QStringList &positionalArguments) {
  if (!addImdbOption.isEmpty()) {
    return {addImdbOption, titleOption};
  }

  for (const QString &argument : positionalArguments) {
    const MymediaUrlRequest request = parseMymediaUrlRequest(argument);
    if (!request.imdbId.isEmpty() && request.action == MymediaUrlAction::Add) {
      return {request.imdbId, titleOption.isEmpty() ? request.title : titleOption};
    }
  }

  return {addImdbOption, titleOption};
}

inline QPair<QString, QString> parseAddRequestCommand(const QString &command) {
  if (!command.startsWith(QStringLiteral("CMD:ADD|"))) {
    return {};
  }

  const QString payload = command.mid(8);
  const qsizetype separator = payload.indexOf('|');
  if (separator < 0) {
    return {payload.trimmed(), QString()};
  }
  return {payload.left(separator).trimmed(), payload.mid(separator + 1).trimmed()};
}

inline QString parseViewRequestCommand(const QString &command) {
  static const QString prefix = QStringLiteral("CMD:VIEW|");
  if (!command.startsWith(prefix)) {
    return {};
  }
  return command.mid(prefix.size()).trimmed();
}
