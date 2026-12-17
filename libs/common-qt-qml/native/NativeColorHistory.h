#pragma once

#include <QColor>
#include <QObject>
#include <QStringList>

class NativeColorHistory final : public QObject {
    Q_OBJECT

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
