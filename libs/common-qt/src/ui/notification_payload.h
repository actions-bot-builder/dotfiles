#pragma once

#include <QDBusMessage>
#include <QString>
#include <QStringList>

namespace CommonUi::Notification {

/// The org.freedesktop.Notifications.Notify call for one toast.
///
/// Split out of sendNotification() so a suite can assert the wire contract
/// without a notification daemon, and therefore without ever showing the
/// person running the tests a toast.
QDBusMessage notificationMessage(const QString &appName, const QString &title,
                                 const QString &body, const QString &icon);

/// The notify-send fallback's argv: the same payload as the bus call.
QStringList notifySendArguments(const QString &appName, const QString &title,
                                const QString &body, const QString &icon);

}
