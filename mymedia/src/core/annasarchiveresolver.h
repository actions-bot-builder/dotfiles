#pragma once

#include <QString>
#include <QUrl>

// Anna's Archive has no official API, so books are resolved by opening the
// user's configured mirror in the system browser with a pre-filled query.
class AnnasArchiveResolver {
public:
  static QString defaultMirror() { return QStringLiteral("https://annas-archive.li"); }

  static QString buildSearchUrl(const QString &mirrorUrl, const QString &title,
                                const QString &author = QString()) {
    QString base = mirrorUrl.trimmed();
    if (base.isEmpty()) {
      base = defaultMirror();
    }
    while (base.endsWith('/')) {
      base.chop(1);
    }
    const QString cleanTitle = title.trimmed();
    const QString cleanAuthor = author.trimmed();
    if (cleanTitle.isEmpty()) {
      return base;
    }
    const QString query =
        cleanAuthor.isEmpty() ? cleanTitle : QStringLiteral("%1 %2").arg(cleanTitle, cleanAuthor);
    return QStringLiteral("%1/search?q=%2")
        .arg(base, QString::fromUtf8(QUrl::toPercentEncoding(query)));
  }
};
