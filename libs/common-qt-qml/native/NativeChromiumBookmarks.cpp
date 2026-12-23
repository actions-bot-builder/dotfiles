#include "NativeChromiumBookmarks.h"

#include <QUrl>

#include <common-qt/chromium_bookmarks.h>

namespace {

QString localPath(const QString &pathOrUrl) {
    const QUrl url = QUrl::fromUserInput(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

QVariantMap toMap(const CommonUi::BookmarkItem &bookmark) {
    return {
        {QStringLiteral("title"), bookmark.title},
        {QStringLiteral("url"), bookmark.url},
        {QStringLiteral("folderPath"), bookmark.folderPath},
        {QStringLiteral("titleLower"), bookmark.titleLower},
        {QStringLiteral("urlLower"), bookmark.urlLower},
        {QStringLiteral("folderLower"), bookmark.folderLower},
        {QStringLiteral("dateAdded"), bookmark.dateAdded},
    };
}

} // namespace

NativeChromiumBookmarks::NativeChromiumBookmarks(QObject *parent)
    : QObject(parent) {}

QString NativeChromiumBookmarks::defaultBookmarksPath() const {
    return CommonUi::ChromiumBookmarks::defaultBookmarksPath();
}

QVariantList NativeChromiumBookmarks::load(const QString &pathOrUrl) const {
    QVariantList bookmarks;
    const auto items = CommonUi::ChromiumBookmarks::load(localPath(pathOrUrl));
    bookmarks.reserve(items.size());
    for (const auto &item : items) {
        bookmarks.append(toMap(item));
    }
    return bookmarks;
}
