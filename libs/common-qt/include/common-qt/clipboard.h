#pragma once

#include <QByteArray>
#include <QString>

namespace CommonUi {

namespace Clipboard {

inline constexpr char kTextPlainUtf8[] = "text/plain;charset=utf-8";

enum class CopyMode {
  /// Hand-off on a worker thread; use from the GUI thread.
  Asynchronous,
  /// use from a worker thread or when the result decides the next step.
  Synchronous,
};

bool copyText(const QString &text,
              const QString &mimeType = QStringLiteral("text/plain;charset=utf-8"),
              CopyMode mode = CopyMode::Asynchronous);

bool copyBytes(const QByteArray &payload, const QString &mimeType,
               QString *error = nullptr);

QByteArray normalizeTextBytes(const QByteArray &bytes);

QString normalizeString(const QString &text);

/// True when the clipboard should hand off to `wl-copy`: a Wayland session with
/// wl-clipboard installed. On X11 and other platforms clipboard operations use
/// QClipboard directly instead of logging a failing helper.
bool waylandCopyAvailable();

}
/// Desktop notifications through the freedesktop.org notification service, so
/// the library needs no KF6 notification dependency.
namespace Notification {

bool sendNotification(
    const QString &title, const QString &body,
    const QString &icon = QStringLiteral("dialog-information"));

}
}