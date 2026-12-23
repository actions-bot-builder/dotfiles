#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QVariantList>
#include <QVariantMap>

class NativeChromiumBookmarks : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeChromiumBookmarks)
    Q_PROPERTY(QString defaultBookmarksPath READ defaultBookmarksPath CONSTANT)

public:
    explicit NativeChromiumBookmarks(QObject *parent = nullptr);

    QString defaultBookmarksPath() const;
    Q_INVOKABLE QVariantList load(const QString &pathOrUrl) const;
};
