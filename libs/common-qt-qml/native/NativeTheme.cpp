#include "NativeTheme.h"
#include "theme_core.h"

#include <QColor>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <QTimer>


namespace {
Q_LOGGING_CATEGORY(logNativeTheme, "commonui.qml.theme")

struct ThemeSnapshot {
    QVariantMap colors;
    QVariantList scoreColors;
    QVariantMap metrics;
};

bool readThemeSnapshot(const QString &path, ThemeSnapshot *snapshot, QString *error) {
    error->clear();
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink()) {
        *snapshot = {};
        return true;
    }

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Could not read shared theme %1: %2")
                     .arg(path, file.errorString());
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        *error = QStringLiteral("Ignoring malformed shared theme %1: %2")
                     .arg(path, parseError.errorString());
        return false;
    }
    if (!document.isObject()) {
        *error = QStringLiteral("Ignoring malformed shared theme %1: expected an object")
                     .arg(path);
        return false;
    }

    const auto config = CommonUi::ThemeCore::readOverrides(document.object(), &snapshot->metrics);
    for (auto it = config.colors.cbegin(); it != config.colors.cend(); ++it)
        snapshot->colors.insert(it.key(), it.value().name());
    for (auto it = config.scoreColors.cbegin(); it != config.scoreColors.cend(); ++it)
        snapshot->scoreColors.append(QVariantMap{{QStringLiteral("threshold"), it.key()},
                                                 {QStringLiteral("color"), it.value().name()}});
    return true;
}
} // namespace

QColor NativeTheme::contrast(const QColor &fill, const QColor &text, const QColor &onAccent) const {
    return CommonUi::ThemeCore::contrast(fill, text, onAccent);
}

QColor NativeTheme::pressedShade(const QColor &fill) const {
    return CommonUi::ThemeCore::pressedShade(fill);
}

// QML holds this value once per engine. No per-button QObject or JS callback
// is needed to evaluate a variant on every hover frame.
QVariantMap NativeTheme::buttonVariants() const {
    using namespace CommonUi;
    const auto color = [this](ColorRole role) -> QColor {
        const auto token = ThemeCore::roleToken(role);
        if (!token)
            return {};
        const auto name = role == ColorRole::AccentHover ? "border-hover" : token + 1;
        const auto it = m_colors.constFind(QString::fromLatin1(name));
        if (it != m_colors.cend())
            return QColor(it->toString());
        for (const auto &entry : ThemeCore::kThemeTokens)
            if (entry.token.substr(1) == name)
                return QColor(QString::fromLatin1(entry.hex.data(), entry.hex.size()));
        return {};
    };
    QVariantMap result;
    const auto add = [&](const char *name, std::optional<StyleVariant> variant, bool small = false) {
        const auto values = ThemeCore::buttonVariant(variant, small, color);
        result.insert(QString::fromLatin1(name), QVariantMap{
            {QStringLiteral("rest"), values.fill}, {QStringLiteral("hover"), values.hoverFill},
            {QStringLiteral("ink"), values.ink}});
    };
    add("default", std::nullopt);
    add("compact", std::nullopt, true);
    add("primary", StyleVariant::Primary);
    add("accent", StyleVariant::Accent);
    add("success", StyleVariant::Success);
    add("warning", StyleVariant::Warning);
    add("danger", StyleVariant::Danger);
    add("muted", StyleVariant::Muted);
    add("flat", StyleVariant::Flat);
    return result;
}

NativeTheme::NativeTheme(QObject *parent)
    : QObject(parent), m_watcher(new QFileSystemWatcher(this)), m_reloadTimer(new QTimer(this)) {
    m_reloadTimer->setSingleShot(true);
    m_reloadTimer->setInterval(120);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &NativeTheme::scheduleReload);
    connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &NativeTheme::scheduleReload);
    connect(m_reloadTimer, &QTimer::timeout, this, [this] {
        reloadFromDisk();
        updateWatchPaths();
    });
    reloadFromDisk();
    updateWatchPaths();
}

QVariantMap NativeTheme::colors() const {
    return m_colors;
}

QVariantList NativeTheme::scoreColors() const {
    return m_scoreColors;
}

QVariantMap NativeTheme::metrics() const {
    return m_metrics;
}

QString NativeTheme::configPath() const {
    if (!m_testFilePath.isEmpty()) {
        return m_testFilePath;
    }
    QString configDirectory = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (configDirectory.isEmpty()) {
        configDirectory = QDir::home().filePath(QStringLiteral(".config"));
    }
    return QDir(configDirectory).filePath(QStringLiteral("commonui/theme.json"));
}

void NativeTheme::setFilePathForTesting(const QString &path) {
    m_testFilePath = path;
    updateWatchPaths();
}

bool NativeTheme::reloadForTesting() {
    return reloadFromDisk();
}

bool NativeTheme::reloadFromDisk() {
    ThemeSnapshot snapshot;
    QString error;
    const QString path = configPath();
    if (!readThemeSnapshot(path, &snapshot, &error)) {
        qCWarning(logNativeTheme).noquote() << error;
        return false;
    }

    if (snapshot.colors == m_colors && snapshot.scoreColors == m_scoreColors &&
        snapshot.metrics == m_metrics) {
        return true;
    }
    m_colors = std::move(snapshot.colors);
    m_scoreColors = std::move(snapshot.scoreColors);
    m_metrics = std::move(snapshot.metrics);
    emit themeChanged();
    return true;
}

void NativeTheme::scheduleReload() {
    m_reloadTimer->start();
}

void NativeTheme::updateWatchPaths() {
    const QString path = configPath();
    const QString configDirectory = QFileInfo(path).absolutePath();
    QString existingDirectory = configDirectory;
    while (!QFileInfo(existingDirectory).isDir()) {
        const QString parent = QFileInfo(existingDirectory).absolutePath();
        if (parent == existingDirectory) {
            return;
        }
        existingDirectory = parent;
    }

    const QStringList directories = m_watcher->directories();
    if (!directories.contains(existingDirectory)) {
        m_watcher->addPath(existingDirectory);
    }
    const QStringList files = m_watcher->files();
    if (QFileInfo::exists(path) && !files.contains(path)) {
        m_watcher->addPath(path);
    }
}
