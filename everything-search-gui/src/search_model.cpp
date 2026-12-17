#include "search_model.h"
#include <common-qt/icons.h>
#include <common-qt/widgets.h>

#include <KSyntaxHighlighting/Definition>
#include <KSyntaxHighlighting/Repository>

#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSet>

namespace {

KSyntaxHighlighting::Repository &syntaxRepository() {
    static KSyntaxHighlighting::Repository repository;
    return repository;
}

bool isVideoExtension(const QString &ext) {
    static const QSet<QString> videoExtensions = {
        QStringLiteral("mp4"),  QStringLiteral("mkv"),  QStringLiteral("avi"),
        QStringLiteral("mov"),  QStringLiteral("webm"), QStringLiteral("flv"),
        QStringLiteral("wmv"),  QStringLiteral("m4v"),  QStringLiteral("ts"),
        QStringLiteral("m2ts"), QStringLiteral("mts"),  QStringLiteral("mpg"),
        QStringLiteral("mpeg"), QStringLiteral("vob"),  QStringLiteral("ogv"),
        QStringLiteral("3gp")};
    return videoExtensions.contains(ext);
}

/// `.ts` and `.mts` are TypeScript modules and MPEG transport streams. Their
/// bytes decide which one the row is; every other video extension is
/// unambiguous and stays cheap to classify.
bool sharesVideoAndTextExtension(const QString &ext) {
    return ext == QLatin1String("ts") || ext == QLatin1String("mts");
}

QString iconCacheKey(const SearchResultItem &item) {
    return QString::number(static_cast<int>(item.kind)) + QLatin1Char(':') + item.fullPath;
}

bool mimeTypeLooksLikeText(const QString &path) {
    // MatchContent ignores the name, so a transport stream resolves to
    // video/mp2t while TypeScript resolves to a text type even when both carry
    // the same .ts or .mts suffix.
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchContent);
    if (mime.inherits(QStringLiteral("text/plain"))) {
        return true;
    }

    // Empty files and data without a magic signature have no text MIME. A NUL
    // byte marks binary data; without one the file is still text (an empty
    // TypeScript file, for example).
    if (mime.name() != QLatin1String("application/octet-stream") &&
        mime.name() != QLatin1String("application/x-zerosize")) {
        return false;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }
    return !file.read(4096).contains('\0');
}

} // namespace

SearchModel::SearchModel(QObject *parent) : QAbstractTableModel(parent) {}

QUrl fileUrlForPathBytes(const QByteArray &path) {
    return QUrl::fromEncoded(QByteArrayLiteral("file://") + path.toPercentEncoding("/"));
}

int SearchModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_items.size());
}

int SearchModel::columnCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : ColumnCount;
}

const SearchResultItem *SearchModel::itemAt(int row) const {
    if (row >= 0 && row < static_cast<int>(m_items.size())) {
        return &m_items[row];
    }
    return nullptr;
}

void SearchModel::clear() {
    beginResetModel();
    m_items.clear();
    m_iconNames.clear();
    endResetModel();
}

void SearchModel::setResults(std::vector<SearchResultItem> results) {
    beginResetModel();
    m_items = std::move(results);
    m_iconNames.clear();
    if (m_lastSortColumn >= 0) {
        performSort(m_lastSortColumn, m_lastSortOrder);
    }
    endResetModel();
}

void SearchModel::sort(int column, Qt::SortOrder order) {
    m_lastSortColumn = column;
    m_lastSortOrder = order;
    if (m_items.empty()) return;

    beginResetModel();
    performSort(column, order);
    endResetModel();
}

void SearchModel::performSort(int column, Qt::SortOrder order) {
    std::stable_sort(m_items.begin(), m_items.end(), [column, order](const SearchResultItem &a, const SearchResultItem &b) {
        if (a.deprioritized != b.deprioritized) {
            return !a.deprioritized && b.deprioritized;
        }

        switch (column) {
        case ColModified:
            if (a.sortTimeSec != b.sortTimeSec) {
                return order == Qt::AscendingOrder ? (a.sortTimeSec < b.sortTimeSec)
                                                   : (a.sortTimeSec > b.sortTimeSec);
            }
            break;
        case ColSize:
            if (a.sizeBytes != b.sizeBytes) {
                return order == Qt::AscendingOrder ? (a.sizeBytes < b.sizeBytes)
                                                   : (a.sizeBytes > b.sizeBytes);
            }
            break;
        case ColName: {
            const int cmp = a.name.compare(b.name, Qt::CaseInsensitive);
            if (cmp != 0) {
                return order == Qt::AscendingOrder ? (cmp < 0) : (cmp > 0);
            }
            break;
        }
        case ColDirectory: {
            const int cmp = a.dir.compare(b.dir, Qt::CaseInsensitive);
            if (cmp != 0) {
                return order == Qt::AscendingOrder ? (cmp < 0) : (cmp > 0);
            }
            break;
        }
        default:
            break;
        }

        return a.pathIdentity() < b.pathIdentity();
    });
}

QVariant SearchModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid()) {
        return {};
    }

    const auto *item = itemAt(index.row());
    if (!item) {
        return {};
    }

    if (role == FullPathRole) return item->fullPath;
    if (role == PathIdentityRole) return item->pathIdentity();
    if (role == KindRole) return static_cast<int>(item->kind);
    if (role == DolphinStatusRole) return static_cast<int>(item->dolphinStatus);
    if (role == DeprioritizedRole) return item->deprioritized;
    if (role == IsDirRole) return item->isDir;
    if (role == SortTimeRole) return item->sortTimeSec;

    if (role == Qt::DisplayRole) {
        switch (index.column()) {
        case ColName:
            return item->name;
        case ColDirectory:
            return item->dir;
        case ColModified: {
            const QDateTime dt = QDateTime::fromSecsSinceEpoch(item->mtimeSec);
            return dt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
        }
        case ColSize:
            return formatSize(item->sizeBytes, item->kind);
        default:
            return {};
        }
    }

    if (role == Qt::ToolTipRole) {
        if (!item->symlinkTarget.isEmpty()) {
            return QStringLiteral("%1 → %2").arg(item->fullPath, item->symlinkTarget);
        }
        return item->fullPath;
    }

    if (role == Qt::DecorationRole && index.column() == ColIcon) {
        const QString key = iconCacheKey(*item);
        auto cached = m_iconNames.constFind(key);
        if (cached == m_iconNames.constEnd()) {
            cached = m_iconNames.insert(key, iconNameForPath(item->fullPath, item->kind));
        }
        return CommonUi::Icons::themeIcon({*cached, QStringLiteral("text-x-generic")},
                                          QStyle::SP_FileIcon);
    }

    return {};
}

QVariant SearchModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
    case ColIcon:
        return {};
    case ColName:
        return QStringLiteral("Name");
    case ColDirectory:
        return QStringLiteral("Directory");
    case ColModified:
        return QStringLiteral("Modified");
    case ColSize:
        return QStringLiteral("Size");
    default:
        return {};
    }
}

/// The base model flags are only Selectable|Enabled, and a view refuses to start
/// a drag for an index without ItemIsDragEnabled — it rubber-bands a selection
/// instead. ItemIsEditable stays off: double-click opens the file, it must not
/// raise an editor.
Qt::ItemFlags SearchModel::flags(const QModelIndex &index) const {
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    return QAbstractTableModel::flags(index) | Qt::ItemIsDragEnabled;
}

QStringList SearchModel::mimeTypes() const {
    return {QStringLiteral("text/uri-list"), QStringLiteral("text/plain")};
}

/// Builds the drag payload for the rows the view handed over. With SelectRows
/// that list repeats every row once per column, so the rows are collected into
/// a set and walked in model order — the drop then arrives in the same order the
/// user sees.
QMimeData *SearchModel::mimeData(const QModelIndexList &indexes) const {
    QSet<int> rows;
    for (const QModelIndex &index : indexes) {
        if (index.isValid()) {
            rows.insert(index.row());
        }
    }

    QStringList paths;
    QList<QUrl> urls;
    for (int row = 0; row < static_cast<int>(m_items.size()); ++row) {
        if (!rows.contains(row)) {
            continue;
        }
        const QString &path = m_items.at(row).fullPath;
        paths.append(path);
        urls.append(fileUrlForPathBytes(m_items.at(row).pathIdentity()));
    }
    if (urls.isEmpty()) {
        return nullptr;
    }

    // text/uri-list is what file-aware targets (Dolphin, GIMP, browser upload
    // widgets) accept; text/plain serves the ones that only ask for text.
    auto *mime = new QMimeData();
    mime->setUrls(urls);
    mime->setText(paths.join(QLatin1Char('\n')));
    return mime;
}

QString SearchModel::formatSize(uint64_t bytes, EsFileKind kind) {
    if (kind == ES_KIND_DIR || kind == ES_KIND_SYMLINK_DIR) {
        return {};
    }
    constexpr uint64_t KiB = 1024;
    constexpr uint64_t MiB = KiB * 1024;
    constexpr uint64_t GiB = MiB * 1024;
    constexpr uint64_t TiB = GiB * 1024;

    if (bytes >= TiB) {
        return QStringLiteral("%1 TiB").arg(bytes / static_cast<double>(TiB), 0, 'f', 2);
    }
    if (bytes >= GiB) {
        return QStringLiteral("%1 GiB").arg(bytes / static_cast<double>(GiB), 0, 'f', 2);
    }
    if (bytes >= MiB) {
        return QStringLiteral("%1 MiB").arg(bytes / static_cast<double>(MiB), 0, 'f', 1);
    }
    if (bytes >= KiB) {
        return QStringLiteral("%1 KiB").arg(bytes / static_cast<double>(KiB), 0, 'f', 1);
    }
    return QStringLiteral("%1 B").arg(bytes);
}

QString SearchModel::iconNameForPath(const QString &path, EsFileKind kind) {
    switch (kind) {
    case ES_KIND_DIR:
        return QStringLiteral("folder");
    case ES_KIND_SYMLINK:
        return QStringLiteral("emblem-symbolic-link");
    case ES_KIND_SYMLINK_DIR:
        return QStringLiteral("folder-symbolic-link");
    case ES_KIND_BROKEN_SYMLINK:
        return QStringLiteral("emblem-unreadable");
    case ES_KIND_PIPE:
        return QStringLiteral("emblem-system");
    case ES_KIND_SOCKET:
        return QStringLiteral("network-server");
    case ES_KIND_BLOCK_DEV:
        return QStringLiteral("drive-harddisk");
    case ES_KIND_CHAR_DEV:
        return QStringLiteral("input-keyboard");
    case ES_KIND_UNKNOWN:
        return QStringLiteral("dialog-question");
    case ES_KIND_FILE:
    case ES_KIND_HARDLINK:
    default:
        break;
    }

    const QFileInfo info(path);
    const QString ext = info.suffix().toLower();
    if (ext == QLatin1String("pdf")) {
        return QStringLiteral("application-pdf");
    }
    if (ext == QLatin1String("png") || ext == QLatin1String("jpg") || ext == QLatin1String("jpeg") ||
        ext == QLatin1String("gif") || ext == QLatin1String("webp") || ext == QLatin1String("bmp") ||
        ext == QLatin1String("tiff") || ext == QLatin1String("svg") || ext == QLatin1String("svgz") ||
        ext == QLatin1String("psd") || ext == QLatin1String("psb") || ext == QLatin1String("xcf") ||
        ext == QLatin1String("kra") || ext == QLatin1String("ico") || ext == QLatin1String("heic") ||
        ext == QLatin1String("avif") || ext == QLatin1String("jxl") || ext == QLatin1String("exr")) {
        return QStringLiteral("image-x-generic");
    }
    if (ext == QLatin1String("mp3") || ext == QLatin1String("flac") || ext == QLatin1String("wav") ||
        ext == QLatin1String("ogg") || ext == QLatin1String("opus") || ext == QLatin1String("aac")) {
        return QStringLiteral("audio-x-generic");
    }

    // A shared name such as .ts is source code only when its bytes are text;
    // otherwise it remains a video container. Unambiguous video names need no
    // file read.
    if (isVideoExtension(ext) &&
        (!sharesVideoAndTextExtension(ext) || !mimeTypeLooksLikeText(path))) {
        return QStringLiteral("video-x-generic");
    }
    if (ext == QLatin1String("zip") || ext == QLatin1String("tar") || ext == QLatin1String("gz") ||
        ext == QLatin1String("bz2") || ext == QLatin1String("xz") || ext == QLatin1String("7z") ||
        ext == QLatin1String("rar") || ext == QLatin1String("zst")) {
        return QStringLiteral("package-x-generic");
    }
    if (ext == QLatin1String("py")) {
        return QStringLiteral("text-x-python");
    }
    if (ext == QLatin1String("html") || ext == QLatin1String("htm")) {
        return QStringLiteral("text-html");
    }
    if (ext == QLatin1String("sh") || ext == QLatin1String("bash")) {
        return QStringLiteral("text-x-script");
    }

    // The syntax repository knows the coding extensions the hardcoded lists
    // above do not, including .ts/.mts/.cts and .tsx.
    const auto definition = syntaxRepository().definitionForFileName(info.fileName());
    if (definition.isValid()) {
        if (definition.name().startsWith(QStringLiteral("TypeScript"))) {
            return QStringLiteral("text-x-typescript");
        }
        return QStringLiteral("text-x-generic");
    }
    return QStringLiteral("text-x-generic");
}
