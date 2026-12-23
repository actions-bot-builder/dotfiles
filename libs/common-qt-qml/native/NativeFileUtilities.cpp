#include "NativeFileUtilities.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>
#include <array>
#include <cstddef>

#include <common-qt/file_backup.h>
#include <common-qt/file_lock.h>
#include <common-qt/file_scan.h>

namespace {

constexpr qint64 kCopyChunkSize = 64 * 1024;
constexpr qint64 kScanChunkSize = 64 * 1024;

QString localPath(const QString &pathOrUrl) {
    const QUrl url = QUrl::fromUserInput(pathOrUrl);
    return url.isLocalFile() ? url.toLocalFile() : pathOrUrl;
}

QVariantMap failure(const QString &error) {
    return {
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), error},
    };
}

struct BackupEntry {
    QString name;
    qint64 timestamp = 0;
    quint64 suffix = 0;
    bool isCurrent = false;
};

BackupEntry backupEntry(const QString &name, const QString &directory,
                        const QRegularExpression &backupNamePattern,
                        const QString &currentName) {
    BackupEntry entry;
    entry.name = name;
    entry.isCurrent = name == currentName;

    const QRegularExpressionMatch match = backupNamePattern.match(name);
    bool timestampOk = false;
    if (match.hasMatch()) {
        entry.timestamp = match.captured(1).toLongLong(&timestampOk);
        if (timestampOk && !match.captured(2).isEmpty()) {
            bool suffixOk = false;
            entry.suffix = match.captured(2).toULongLong(&suffixOk);
            timestampOk = suffixOk;
        }
    }
    if (!timestampOk) {
        entry.timestamp = QFileInfo(QDir(directory).filePath(name))
                              .lastModified().toMSecsSinceEpoch();
    }
    return entry;
}

} // namespace

NativeFileUtilities::NativeFileUtilities(QObject *parent)
    : QObject(parent) {}

NativeFileUtilities::~NativeFileUtilities() = default;

bool NativeFileUtilities::lockHeld() const {
    return m_lock && m_lock->held();
}

QString NativeFileUtilities::lockedPath() const {
    return m_lockedPath;
}

QString NativeFileUtilities::lastBackupPath() const {
    return m_lastBackupPath;
}

QString NativeFileUtilities::lastError() const {
    return m_lastError;
}

QVariantMap NativeFileUtilities::countTextLines(const QString &pathOrUrl,
                                                 qint64 maxSizeBytes) {
    const QString path = localPath(pathOrUrl);
    const QFileInfo info(path);
    if (!info.isFile() || !info.isReadable()) {
        return failure(QStringLiteral("File is missing or unreadable"));
    }
    if (maxSizeBytes < 0) {
        return failure(QStringLiteral("Maximum file size must not be negative"));
    }
    if (info.size() > maxSizeBytes) {
        return failure(QStringLiteral("File exceeds the configured size limit"));
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return failure(file.errorString());
    }
    std::array<char, 1024> firstBlock{};
    const qint64 firstBlockSize =
        file.read(firstBlock.data(), static_cast<qint64>(firstBlock.size()));
    if (firstBlockSize < 0) {
        return failure(file.errorString());
    }
    for (qint64 index = 0; index < firstBlockSize; ++index) {
        if (firstBlock[static_cast<std::size_t>(index)] == '\0') {
            return failure(QStringLiteral("File contains binary data in its first block"));
        }
    }
    if (!file.seek(0)) {
        return failure(file.errorString());
    }

    quint64 lineCount = 0;
    qint64 bytesReadTotal = 0;
    std::array<char, static_cast<std::size_t>(kScanChunkSize)> buffer{};
    while (true) {
        const qint64 bytesRemaining = maxSizeBytes - bytesReadTotal;
        const qint64 requestSize = bytesRemaining < kScanChunkSize
            ? bytesRemaining + 1
            : kScanChunkSize;
        const qint64 bytesRead = file.read(buffer.data(), requestSize);
        if (bytesRead < 0) {
            return failure(file.errorString());
        }
        if (bytesRead == 0) {
            break;
        }
        bytesReadTotal += bytesRead;
        if (bytesReadTotal > maxSizeBytes) {
            return failure(QStringLiteral("File exceeds the configured size limit"));
        }
        for (qint64 index = 0; index < bytesRead; ++index) {
            if (buffer[static_cast<std::size_t>(index)] == '\n') {
                ++lineCount;
            }
        }
    }
    return {
        {QStringLiteral("ok"), true},
        {QStringLiteral("error"), QString()},
        {QStringLiteral("lineCount"), QVariant::fromValue(lineCount)},
    };
}

QVariantMap NativeFileUtilities::directoryTotals(const QString &pathOrUrl,
                                                  int maxDirectories) {
    const QString path = localPath(pathOrUrl);
    const QFileInfo info(path);
    if (!info.isDir() || !info.isReadable()) {
        return failure(QStringLiteral("Directory is missing or unreadable"));
    }
    if (maxDirectories < 0) {
        return failure(QStringLiteral("Directory limit must not be negative"));
    }
    if (maxDirectories == 0) {
        return {
            {QStringLiteral("ok"), true},
            {QStringLiteral("error"), QString()},
            {QStringLiteral("totalBytes"), QVariant::fromValue(quint64(0))},
            {QStringLiteral("totalLines"), QVariant::fromValue(quint64(0))},
        };
    }

    const auto totals = CommonUi::FileScan::directoryTotals(path, maxDirectories);
    return {
        {QStringLiteral("ok"), true},
        {QStringLiteral("error"), QString()},
        {QStringLiteral("totalBytes"), QVariant::fromValue(totals.first)},
        {QStringLiteral("totalLines"), QVariant::fromValue(totals.second)},
    };
}

QString NativeFileUtilities::defaultBackupDirectory(const QString &appName) const {
    return CommonUi::FileBackup::defaultBackupDirectory(appName);
}

bool NativeFileUtilities::backupFile(const QString &pathOrUrl, const QString &appName,
                                     int maxBackups,
                                     const QString &backupDirectoryOrUrl) {
    setLastError(QString());
    setLastBackupPath(QString());

    const QString sourcePath = localPath(pathOrUrl);
    QFileInfo sourceInfo(sourcePath);
    if (!sourceInfo.isFile() || sourceInfo.size() <= 0 || !sourceInfo.isReadable()) {
        setLastError(QStringLiteral("Source file is missing, empty or unreadable"));
        return false;
    }
    if (backupDirectoryOrUrl.isEmpty() && appName.trimmed().isEmpty()) {
        setLastError(QStringLiteral("An application name is required for the default backup location"));
        return false;
    }

    const QString backupDirectory = backupDirectoryOrUrl.isEmpty()
        ? defaultBackupDirectory(appName)
        : localPath(backupDirectoryOrUrl);
    QDir directory(backupDirectory);
    if (!directory.exists() && !directory.mkpath(QStringLiteral("."))) {
        setLastError(QStringLiteral("Could not create the backup directory"));
        return false;
    }

    const QString fileName = sourceInfo.fileName();
    CommonUi::FileLock backupLock(
        directory.filePath(QStringLiteral(".") + fileName + QStringLiteral(".backup.lock")),
        false);
    if (!backupLock.held()) {
        setLastError(QStringLiteral("A backup for this file is already in progress"));
        return false;
    }

    const QString stamp = QString::number(QDateTime::currentMSecsSinceEpoch());
    QString backupName = fileName + QLatin1Char('.') + stamp;
    for (int suffix = 1; QFileInfo::exists(directory.filePath(backupName)); ++suffix) {
        backupName = fileName + QLatin1Char('.') + stamp + QLatin1Char('-') + QString::number(suffix);
    }

    QFile source(sourcePath);
    if (!source.open(QIODevice::ReadOnly)) {
        setLastError(source.errorString());
        return false;
    }
    const qint64 expectedSize = source.size();
    if (expectedSize <= 0) {
        setLastError(QStringLiteral("Source file became empty before it could be backed up"));
        return false;
    }

    QSaveFile destination(directory.filePath(backupName));
    destination.setDirectWriteFallback(false);
    if (!destination.open(QIODevice::WriteOnly)) {
        setLastError(destination.errorString());
        return false;
    }

    qint64 copied = 0;
    while (copied < expectedSize) {
        const qint64 remaining = expectedSize - copied;
        const QByteArray chunk = source.read(qMin<qint64>(kCopyChunkSize, remaining));
        if (chunk.isEmpty()) {
            setLastError(source.error() == QFileDevice::NoError
                ? QStringLiteral("Source file changed while the backup was being copied")
                : source.errorString());
            destination.cancelWriting();
            return false;
        }
        if (destination.write(chunk) != chunk.size()) {
            setLastError(destination.errorString());
            destination.cancelWriting();
            return false;
        }
        copied += chunk.size();
    }
    const QByteArray trailingByte = source.read(1);
    if (copied != expectedSize || source.error() != QFileDevice::NoError ||
        !trailingByte.isEmpty()) {
        setLastError(QStringLiteral("Source file changed while the backup was being copied"));
        destination.cancelWriting();
        return false;
    }
    if (!destination.commit()) {
        setLastError(destination.errorString());
        return false;
    }

    setLastBackupPath(directory.filePath(backupName));
    const QString prefix = fileName + QLatin1Char('.');
    const QStringList siblingNames = directory.entryList(
        {prefix + QStringLiteral("*")}, QDir::Files);
    const QRegularExpression backupNamePattern(
        QLatin1Char('^') + QRegularExpression::escape(prefix) +
        QStringLiteral("([0-9]+)(?:-([0-9]+))?$"));
    QList<BackupEntry> siblings;
    siblings.reserve(siblingNames.size());
    for (const QString &name : siblingNames) {
        siblings.append(backupEntry(name, backupDirectory, backupNamePattern, backupName));
    }
    std::sort(siblings.begin(), siblings.end(), [](const BackupEntry &left,
                                                    const BackupEntry &right) {
        // The backup just committed is always retained, even if the system
        // clock moved backwards relative to an existing backup.
        if (left.isCurrent != right.isCurrent) {
            return !left.isCurrent;
        }
        if (left.timestamp != right.timestamp) {
            return left.timestamp < right.timestamp;
        }
        if (left.suffix != right.suffix) {
            return left.suffix < right.suffix;
        }
        return QString::compare(left.name, right.name, Qt::CaseSensitive) < 0;
    });
    const int retainedBackups = qMax(1, maxBackups);
    while (siblings.size() > retainedBackups) {
        QFile::remove(directory.filePath(siblings.takeFirst().name));
    }
    return true;
}

bool NativeFileUtilities::acquireLock(const QString &pathOrUrl, bool blocking) {
    const QString path = localPath(pathOrUrl);
    auto lock = std::make_unique<CommonUi::FileLock>(path, blocking);
    if (!lock->held()) {
        setLastError(QStringLiteral("Could not acquire the file lock"));
        return false;
    }
    m_lockedPath = path;
    m_lock = std::move(lock);
    setLastError(QString());
    emit lockChanged();
    return true;
}

void NativeFileUtilities::releaseLock() {
    const bool hadLock = lockHeld() || !m_lockedPath.isEmpty();
    m_lock.reset();
    m_lockedPath.clear();
    if (hadLock) {
        emit lockChanged();
    }
}

void NativeFileUtilities::setLastError(const QString &error) {
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    emit lastErrorChanged();
}

void NativeFileUtilities::setLastBackupPath(const QString &path) {
    if (m_lastBackupPath == path) {
        return;
    }
    m_lastBackupPath = path;
    emit lastBackupPathChanged();
}
