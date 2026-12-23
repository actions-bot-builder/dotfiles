#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QColor>
#include <QObject>
#include <QStringList>

class NativeColorHistory final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeColorHistory)
    QML_SINGLETON

public:
    explicit NativeColorHistory(QObject *parent = nullptr);

    Q_INVOKABLE QStringList customColors() const;
    Q_INVOKABLE bool rememberCustomColor(const QColor &color);
    Q_INVOKABLE QString storePath() const;

    // Test seam. This is intentionally not invokable from QML.
    void setFilePathForTesting(const QString &path);

private:
    QString resolvedStorePath() const;
    QString m_testFilePath;
};
