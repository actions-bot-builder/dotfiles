#pragma once

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class NativeChromiumBookmarks : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString defaultBookmarksPath READ defaultBookmarksPath CONSTANT)

public:
    explicit NativeChromiumBookmarks(QObject *parent = nullptr);

    QString defaultBookmarksPath() const;
    Q_INVOKABLE QVariantList load(const QString &pathOrUrl) const;
};
