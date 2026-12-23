#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QColor>
#include <QHash>
#include <QMap>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class QFileSystemWatcher;
class QTimer;

class NativeTheme final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeTheme)
    QML_SINGLETON
    Q_PROPERTY(QVariantMap buttonVariants READ buttonVariants NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY themeChanged)
    Q_PROPERTY(QVariantList scoreColors READ scoreColors NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap metrics READ metrics NOTIFY themeChanged)
    Q_PROPERTY(bool developmentBuild READ developmentBuild CONSTANT)

public:
    explicit NativeTheme(QObject *parent = nullptr);

    bool developmentBuild() const;
    QVariantMap buttonVariants() const;
    Q_INVOKABLE double colorContrastRatio(const QColor &first, const QColor &second) const;
    Q_INVOKABLE QColor contrast(const QColor &fill, const QColor &text, const QColor &onAccent) const;
    Q_INVOKABLE QColor pressedShade(const QColor &fill) const;
    Q_INVOKABLE QColor buttonFill(bool enabled, bool checked, const QColor &rest,
                                 const QColor &hovered, const QColor &disabled,
                                 const QColor &selected, const QColor &selectedHover,
                                 bool hover, bool press) const;
    QVariantMap colors() const;
    QVariantList scoreColors() const;
    Q_INVOKABLE QColor scoreColor(double score, const QColor &empty) const;
    QVariantMap metrics() const;
    QString configPath() const;

    // Test seams. These are intentionally not invokable from QML.
    void setFilePathForTesting(const QString &path);
    bool reloadForTesting();

signals:
    void themeChanged();

private:
    bool reloadFromDisk();
    void scheduleReload();
    void updateWatchPaths();

    QFileSystemWatcher *m_watcher = nullptr;
    QTimer *m_reloadTimer = nullptr;
    QString m_testFilePath;
    QHash<QString, QColor> m_colors;
    QMap<double, QColor> m_scoreColors;
    QVariantMap m_metrics;
};
