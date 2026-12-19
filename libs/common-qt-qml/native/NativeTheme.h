#pragma once

#include <QColor>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class QFileSystemWatcher;
class QTimer;

class NativeTheme final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap buttonVariants READ buttonVariants NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY themeChanged)
    Q_PROPERTY(QVariantList scoreColors READ scoreColors NOTIFY themeChanged)
    Q_PROPERTY(QVariantMap metrics READ metrics NOTIFY themeChanged)

public:
    explicit NativeTheme(QObject *parent = nullptr);

    QVariantMap buttonVariants() const;
    Q_INVOKABLE QColor contrast(const QColor &fill, const QColor &text, const QColor &onAccent) const;
    Q_INVOKABLE QColor pressedShade(const QColor &fill) const;
    QVariantMap colors() const;
    QVariantList scoreColors() const;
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
    QVariantMap m_colors;
    QVariantList m_scoreColors;
    QVariantMap m_metrics;
};
