#include "NativeTheme.h"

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
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <QVector>

#include <algorithm>
#include <cmath>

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

    // Keep this allow-list aligned with CommonUi::themeColorTokenNames().
    static const QSet<QString> supportedColorNames{
        QStringLiteral("window"), QStringLiteral("surface"),
        QStringLiteral("combo-popup-surface"), QStringLiteral("combo-popup-background"),
        QStringLiteral("input-surface"), QStringLiteral("elevated"),
        QStringLiteral("raised"), QStringLiteral("pressed"), QStringLiteral("focused"),
        QStringLiteral("selection"), QStringLiteral("selection-hover"),
        QStringLiteral("selection-toggled-hover"), QStringLiteral("selection-inactive"),
        QStringLiteral("row-hover"), QStringLiteral("alternate-row"),
        QStringLiteral("disk-usage"), QStringLiteral("border"),
        QStringLiteral("border-subtle"), QStringLiteral("border-hover"),
        QStringLiteral("accent"), QStringLiteral("accent-text"), QStringLiteral("text"),
        QStringLiteral("muted"), QStringLiteral("dim"), QStringLiteral("on-accent"),
        QStringLiteral("success"), QStringLiteral("success-hover"),
        QStringLiteral("success-deep"), QStringLiteral("success-deep-hover"),
        QStringLiteral("danger"), QStringLiteral("danger-hover"),
        QStringLiteral("warning"), QStringLiteral("warning-hover"),
        QStringLiteral("warning-border"), QStringLiteral("orange"),
        QStringLiteral("cyan"), QStringLiteral("teal"), QStringLiteral("violet"),
        QStringLiteral("violet-deep"), QStringLiteral("rose"),
        QStringLiteral("score-excellent-ink"), QStringLiteral("error-surface"),
    };
    const QJsonObject root = document.object();
    const QJsonObject storedColors = root.value(QStringLiteral("colors")).toObject();
    for (auto it = storedColors.constBegin(); it != storedColors.constEnd(); ++it) {
        if (!supportedColorNames.contains(it.key()) || !it.value().isString()) {
            continue;
        }
        const QColor color(it.value().toString());
        if (color.isValid()) {
            snapshot->colors.insert(it.key(), color.name());
        }
    }

    QVector<QPair<double, QVariantMap>> scoreStops;
    const QJsonObject storedScoreColors = root.value(QStringLiteral("score_colors")).toObject();
    for (auto it = storedScoreColors.constBegin(); it != storedScoreColors.constEnd(); ++it) {
        bool ok = false;
        const double threshold = it.key().toDouble(&ok);
        const QColor color(it.value().toString());
        if (!ok || !std::isfinite(threshold) || !color.isValid()) {
            continue;
        }
        scoreStops.append({threshold,
                           {{QStringLiteral("threshold"), threshold},
                            {QStringLiteral("color"), color.name()}}});
    }
    std::stable_sort(scoreStops.begin(), scoreStops.end(), [](const auto &left, const auto &right) {
        return left.first < right.first;
    });
    for (const auto &stop : scoreStops) {
        snapshot->scoreColors.append(stop.second);
    }

    const auto readMetric = [&root, snapshot](const QString &name, int minimum, int maximum) {
        const QJsonValue value = root.value(name);
        if (!value.isDouble()) {
            return;
        }
        const double number = value.toDouble();
        if (!std::isfinite(number) || std::floor(number) != number) {
            return;
        }
        snapshot->metrics.insert(
            name, static_cast<int>(std::clamp(number, static_cast<double>(minimum),
                                              static_cast<double>(maximum))));
    };
    readMetric(QStringLiteral("base_font_px"), 9, 24);
    readMetric(QStringLiteral("hint_indent_px"), 0, 40);
    readMetric(QStringLiteral("corner_radius_px"), 0, 24);
    readMetric(QStringLiteral("control_height_px"), 16, 48);
    readMetric(QStringLiteral("table_row_height_px"), 0, 64);
    readMetric(QStringLiteral("code_font_px"), 9, 32);
    return true;
}
} // namespace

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
