#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QVariantMap>

class NativeSettings final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeSettings)
    QML_SINGLETON

public:
    explicit NativeSettings(QObject *parent = nullptr);

    Q_INVOKABLE QVariantMap loadState(const QString &key) const;
    Q_INVOKABLE bool saveState(const QString &key, const QVariantMap &state);
    Q_INVOKABLE bool clearState(const QString &key);
    Q_INVOKABLE int loadUiScalePercent(const QString &appName) const;
    Q_INVOKABLE bool saveUiScalePercent(const QString &appName, int percent);
    Q_INVOKABLE QString uiScaleConfigPath(const QString &appName) const;

    // Test seam. This is intentionally not invokable from QML.
    void setFilePathForTesting(const QString &path);
    void setConfigRootForTesting(const QString &path);

private:
    QString stateFilePath() const;
    QString m_testFilePath;
    QString m_testConfigRoot;
};
