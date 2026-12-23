#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QByteArray>
#include <QObject>
#include <QThreadPool>

class NativeClipboard final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeClipboard)
    QML_SINGLETON

public:
    explicit NativeClipboard(QObject *parent = nullptr);
    ~NativeClipboard() override;

    Q_INVOKABLE bool copyText(const QString &text,
                              const QString &mimeType = QStringLiteral("text/plain;charset=utf-8"));
    Q_INVOKABLE bool copyBytes(const QByteArray &payload, const QString &mimeType);
    Q_INVOKABLE bool sendNotification(const QString &title, const QString &body,
                                      const QString &icon = QStringLiteral("dialog-information"));

private:
    QThreadPool m_pool;
};
