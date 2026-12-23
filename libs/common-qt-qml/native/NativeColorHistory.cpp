#include "NativeColorHistory.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLockFile>
#include <QLoggingCategory>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QStandardPaths>

namespace {
Q_LOGGING_CATEGORY(logNativeColorHistory, "commonui.qml.colorhistory")

const QString kCacheApplication = QStringLiteral("common-qt");
const QString kCacheFile = QStringLiteral("custom-colors.json");
const QString kColorsKey = QStringLiteral("colors");
// Keep in sync with QColorDialog::customCount() in the CommonQt color picker.
constexpr int kCustomColorLimit = 16;

QString colorToHex(const QColor &color) {
    QString hex = color.name(QColor::HexRgb).toUpper();
    if (color.alpha() != 255) {
        hex += QStringLiteral("%1").arg(color.alpha(), 2, 16, QLatin1Char('0')).toUpper();
    }
    return hex;
}

bool isStoredColor(const QString &value) {
    if ((value.size() != 7 && value.size() != 9) || !value.startsWith(QLatin1Char('#'))) {
        return false;
    }
    for (qsizetype i = 1; i < value.size(); ++i) {
        const QChar character = value.at(i);
        const QChar upper = character.toUpper();
        if (!((character >= QLatin1Char('0') && character <= QLatin1Char('9')) ||
              (upper >= QLatin1Char('A') && upper <= QLatin1Char('F')))) {
            return false;
        }
    }
    return true;
}

QStringList colorsFromRoot(const QJsonObject &root) {
    QStringList colors;
    const QJsonArray stored = root.value(kColorsKey).toArray();
    for (const QJsonValue &entry : stored) {
        if (!entry.isString()) {
            continue;
        }
        const QString value = entry.toString().toUpper();
        if (isStoredColor(value) && !colors.contains(value) && colors.size() < kCustomColorLimit) {
            colors.append(value);
        }
    }
    return colors;
}

bool readStore(const QString &path, QJsonObject *root, QString *error) {
    error->clear();
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        *root = {};
        return true;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Could not read color history %1: %2")
                     .arg(path, file.errorString());
        return false;
    }
    const QByteArray bytes = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        *error = QStringLiteral("Could not read color history %1: %2")
                     .arg(path, file.errorString());
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        *error = QStringLiteral("Ignoring malformed color history %1: %2")
                     .arg(path, parseError.errorString());
        return false;
    }

    *root = document.object();
    const QJsonValue colors = root->value(kColorsKey);
    if (!colors.isUndefined() && !colors.isArray()) {
        *error = QStringLiteral("Ignoring malformed color history %1: expected a colors array")
                     .arg(path);
        return false;
    }
    return true;
}

bool writeStore(const QString &path, const QJsonObject &root, QString *error) {
    error->clear();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("Could not open color history %1: %2")
                     .arg(path, file.errorString());
        return false;
    }
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size()) {
        *error = QStringLiteral("Could not write color history %1: %2")
                     .arg(path, file.errorString());
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        *error = QStringLiteral("Could not atomically save color history %1: %2")
                     .arg(path, file.errorString());
        return false;
    }
    return true;
}

} // namespace

NativeColorHistory::NativeColorHistory(QObject *parent) : QObject(parent) {}

QStringList NativeColorHistory::customColors() const {
    const QString path = resolvedStorePath();
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        return {};
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeColorHistory) << "Could not lock color history for read:" << path;
        return {};
    }

    QJsonObject root;
    QString error;
    if (!readStore(path, &root, &error)) {
        qCWarning(logNativeColorHistory).noquote() << error;
        return {};
    }
    return colorsFromRoot(root);
}

bool NativeColorHistory::rememberCustomColor(const QColor &color) {
    if (!color.isValid()) {
        return false;
    }

    const QString path = resolvedStorePath();
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        qCWarning(logNativeColorHistory) << "Could not create color history directory:"
                                         << info.absolutePath();
        return false;
    }

    QLockFile lock(path + QStringLiteral(".lock"));
    lock.setStaleLockTime(30000);
    if (!lock.tryLock(1000)) {
        qCWarning(logNativeColorHistory) << "Could not lock color history for write:" << path;
        return false;
    }

    QJsonObject root;
    QString error;
    if (!readStore(path, &root, &error)) {
        qCWarning(logNativeColorHistory).noquote()
            << "Refusing to overwrite unreadable color history:" << error;
        return false;
    }

    QStringList colors = colorsFromRoot(root);
    const QString hex = colorToHex(color);
    colors.removeAll(hex);
    colors.prepend(hex);
    while (colors.size() > kCustomColorLimit) {
        colors.removeLast();
    }

    QJsonArray stored;
    for (const QString &entry : colors) {
        stored.append(entry);
    }
    root.insert(kColorsKey, stored);
    if (!writeStore(path, root, &error)) {
        qCWarning(logNativeColorHistory).noquote() << error;
        return false;
    }
    return true;
}

QString NativeColorHistory::storePath() const {
    return resolvedStorePath();
}

void NativeColorHistory::setFilePathForTesting(const QString &path) {
    m_testFilePath = path;
}

QString NativeColorHistory::resolvedStorePath() const {
    if (!m_testFilePath.isEmpty()) {
        return m_testFilePath;
    }

    QString cacheDirectory = qEnvironmentVariable("XDG_CACHE_HOME");
    if (cacheDirectory.isEmpty()) {
        cacheDirectory = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
        if (cacheDirectory.isEmpty()) {
            cacheDirectory = QDir::homePath() + QStringLiteral("/.cache");
        }
    }
    return cacheDirectory + QLatin1Char('/') + kCacheApplication + QLatin1Char('/') + kCacheFile;
}
