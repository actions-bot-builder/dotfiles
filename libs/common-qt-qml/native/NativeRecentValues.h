#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QStringList>

namespace CommonUi {
class RecentValues;
}

class NativeRecentValues : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeRecentValues)
    Q_PROPERTY(QString storageFilePath READ storageFilePath WRITE setStorageFilePath
               NOTIFY storageFilePathChanged)
    Q_PROPERTY(int maxEntries READ maxEntries WRITE setMaxEntries NOTIFY maxEntriesChanged)
    Q_PROPERTY(bool caseSensitive READ caseSensitive WRITE setCaseSensitive NOTIFY caseSensitiveChanged)
    Q_PROPERTY(QStringList values READ values NOTIFY valuesChanged)

public:
    explicit NativeRecentValues(QObject *parent = nullptr);

    QString storageFilePath() const;
    void setStorageFilePath(const QString &path);

    int maxEntries() const;
    void setMaxEntries(int maxEntries);

    bool caseSensitive() const;
    void setCaseSensitive(bool caseSensitive);

    QStringList values() const;

    Q_INVOKABLE QStringList load() const;
    Q_INVOKABLE bool remember(const QString &value);
    Q_INVOKABLE bool save(const QStringList &values);

signals:
    void storageFilePathChanged();
    void maxEntriesChanged();
    void caseSensitiveChanged();
    void valuesChanged();

private:
    CommonUi::RecentValues makeHistory() const;

    QString m_storageFilePath;
    int m_maxEntries = 50;
    bool m_caseSensitive = false;
};
