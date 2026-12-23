#include "common-qt/clipboard.h"

#include <common-qt/browser_launcher.h>

#include "notification_payload.h"

#include <common-qt/widgets.h>
#include <QMimeData>
#include <QRunnable>
#include <QStringConverter>
#include <QThreadPool>

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QProcess>
#include <QStandardPaths>
#include <QVariantMap>

#include <atomic>

namespace CommonUi {

namespace {

/// External helpers are pointless in tests, CI and offscreen sessions, where
/// nothing will ever paste the payload. Suites that mock `wl-copy` opt back in
/// with COMMON_UI_FORCE_CLIPBOARD_HELPER=1.
bool helpersSuppressed() {
  if (qEnvironmentVariableIsSet("COMMON_UI_NO_CLIPBOARD_HELPER")) {
    return true;
  }
  if (qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER")) {
    return false;
  }
  return externalLaunchSuppressed();
}

/// wl-copy only reaches a Wayland compositor. An X11 session (still common on
/// Plasma and other desktops) or a Wayland session without wl-clipboard has no
/// use for it, and falling back silently to QClipboard is the correct result.
bool waylandSession() {
  const QString platform = QGuiApplication::platformName();
  if (platform == QLatin1String("wayland") ||
      platform.startsWith(QLatin1String("wayland-"))) {
    return true;
  }
  return !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
}

bool clipboardHelperUsable() {
  if (helpersSuppressed()) {
    return false;
  }
  if (!waylandSession() &&
      !qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER")) {
    return false;
  }
  return !QStandardPaths::findExecutable(QStringLiteral("wl-copy")).isEmpty();
}

bool runClipboardCommand(const QString &program, const QStringList &arguments,
                         const QByteArray &payload, QString *error) {
  QProcess helper;
  helper.start(program, arguments);
  if (!helper.waitForStarted(2000)) {
    if (error) {
      *error = helper.errorString();
    }
    return false;
  }

  helper.write(payload);
  helper.closeWriteChannel();
  if (!helper.waitForFinished(10000)) {
    helper.kill();
    helper.waitForFinished(500);
    if (error) {
      *error = QStringLiteral("timed out");
    }
    return false;
  }

  if (helper.exitStatus() != QProcess::NormalExit || helper.exitCode() != 0) {
    if (error) {
      *error = QString::fromUtf8(helper.readAllStandardError()).trimmed();
      if (error->isEmpty()) {
        *error = QStringLiteral("%1 exited with %2")
                     .arg(program)
                     .arg(helper.exitCode());
      }
    }
    return false;
  }

  if (error) {
    error->clear();
  }
  return true;
}

/// True when a systemd user manager is reachable. KDE starts applications as
/// transient services with KillMode=control-group, which kills the forked
/// wl-copy daemon together with the app. Running wl-copy in its own transient
/// service with KillMode=none keeps the clipboard owner alive.
bool systemdClipboardHandoffAvailable() {
  // Tests replace wl-copy with a mock; sending that through systemd-run would
  // bypass the mock and hit the real clipboard.
  if (qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER") ||
      qEnvironmentVariableIsSet("COMMON_UI_DISABLE_SYSTEMD_CLIPBOARD")) {
    return false;
  }

  static const bool available = [] {
    if (QStandardPaths::findExecutable(QStringLiteral("systemd-run")).isEmpty()) {
      return false;
    }
    const QString runtime =
        QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    return !runtime.isEmpty() &&
           QFileInfo::exists(runtime + QStringLiteral("/systemd/private"));
  }();
  return available;
}

QString nextClipboardUnitName() {
  static std::atomic<quint64> counter{0};
  return QStringLiteral("common-qt-clipboard-%1-%2")
      .arg(QCoreApplication::applicationPid())
      .arg(counter.fetch_add(1, std::memory_order_relaxed));
}

bool pipeToWaylandCopy(const QByteArray &payload, const QString &mimeType,
                       QString *error = nullptr) {
  // Resolve wl-copy up front: systemd-run starts the command with the service
  // manager's PATH, which may not include a user-local install.
  const QString wlCopy =
      QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
  if (wlCopy.isEmpty()) {
    if (error) {
      *error = QStringLiteral("wl-copy was not found in PATH");
    }
    return false;
  }

  const QStringList wlCopyArgs{QStringLiteral("--type"), mimeType};

  if (systemdClipboardHandoffAvailable()) {
    QString systemdError;
    const QStringList systemdArgs{
        QStringLiteral("--user"),
        QStringLiteral("--pipe"),
        QStringLiteral("--quiet"),
        QStringLiteral("--collect"),
        QStringLiteral("--unit=%1").arg(nextClipboardUnitName()),
        QStringLiteral("--property=KillMode=none"),
        QStringLiteral("--"),
        wlCopy,
        QStringLiteral("--type"),
        mimeType,
    };
    if (runClipboardCommand(QStringLiteral("systemd-run"), systemdArgs,
                            payload, &systemdError)) {
      if (error) {
        error->clear();
      }
      return true;
    }
    qWarning().noquote()
        << "common-qt: systemd clipboard hand-off failed:" << systemdError
        << "- retrying wl-copy directly";
  }

  return runClipboardCommand(wlCopy, wlCopyArgs, payload, error);
}

/// Dedicated pool for the fire-and-forget wl-copy hand-offs.
///
/// They cannot join the global pool: a task still running
/// QStandardPaths/QProcess calls while the process tears down races with
/// static destruction. This pool lives exactly as long as the process and
/// drains itself on the way out, bounded so a wedged helper cannot hang exit.
class ClipboardCopyPool {
public:
  ClipboardCopyPool() { m_pool.setMaxThreadCount(1); }
  ~ClipboardCopyPool() { m_pool.waitForDone(3000); }

  void start(QRunnable *task) { m_pool.start(task); }

private:
  QThreadPool m_pool;
};

ClipboardCopyPool &clipboardCopyPool() {
  static ClipboardCopyPool pool;
  return pool;
}

class WaylandCopyTask : public QRunnable {
public:
  WaylandCopyTask(QByteArray payload, QString mimeType)
      : m_payload(std::move(payload)), m_mimeType(std::move(mimeType)) {}

  void run() override {
    QString error;
    if (!pipeToWaylandCopy(m_payload, m_mimeType, &error)) {
      qWarning().noquote() << "common-qt: wl-copy failed:" << error;
    }
  }

private:
  QByteArray m_payload;
  QString m_mimeType;
};

bool looksLikeText(const QString &text) {
  if (text.isEmpty() || text.contains(QChar(0))) {
    return false;
  }

  int control = 0;
  for (const QChar ch : text) {
    const ushort value = ch.unicode();
    if (value < 0x20 && value != '\n' && value != '\r' && value != '\t') {
      ++control;
    }
  }
  return control <= std::max<qsizetype>(1, text.size() / 100);
}

QByteArray decodeUtf16(const QByteArray &data,
                       QStringConverter::Encoding encoding, bool &ok) {
  QStringDecoder decoder(encoding);
  const QString text = decoder.decode(data);
  ok = !decoder.hasError() && looksLikeText(text);
  return ok ? text.toUtf8() : QByteArray();
}

bool isTextMimeType(const QString &mimeType) {
  return mimeType.startsWith(QStringLiteral("text/"), Qt::CaseInsensitive);
}

/// False for QCoreApplication-only processes, which have no clipboard.
bool setQtClipboardText(const QString &text) {
  if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
    return false;
  }
  QGuiApplication::clipboard()->setText(text);
  return true;
}

QString notificationAppName() {
  const QString name = QCoreApplication::applicationName();
  return name.isEmpty() ? QStringLiteral("common-qt") : name;
}

/// Posts through org.freedesktop.Notifications. Every desktop that shows a
/// toast (Plasma, GNOME, Xfce, Cinnamon, Mate, dunst, mako, swaync) implements
/// this bus service, so no KF6 notification library is needed.
bool postNotificationThroughBus(const QString &title, const QString &body,
                                const QString &icon, const QString &appName) {
  QDBusConnection bus = QDBusConnection::sessionBus();
  QDBusConnectionInterface *busInterface = bus.interface();
  if (!bus.isConnected() || busInterface == nullptr) {
    return false;
  }

  // send() only reports that the message was queued, so the daemon has to be
  // looked up first; otherwise a session without one would silently swallow
  // every toast and the notify-send fallback would never run.
  const QDBusReply<bool> registered =
      busInterface->isServiceRegistered(QStringLiteral("org.freedesktop.Notifications"));
  if (!registered.isValid() || !registered.value()) {
    return false;
  }

  return bus.send(Notification::notificationMessage(appName, title, body, icon));
}

/// notify-send is the fallback for sessions where Qt cannot reach the session
/// bus itself (containers, a bus address the process was not given).
bool postNotificationThroughHelper(const QString &title, const QString &body,
                                   const QString &icon, const QString &appName) {
  const QString helper = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
  if (helper.isEmpty()) {
    return false;
  }
  return QProcess::startDetached(helper, Notification::notifySendArguments(appName, title, body, icon));
}

}
namespace Clipboard {

bool waylandCopyAvailable() { return clipboardHelperUsable(); }

QByteArray normalizeTextBytes(const QByteArray &input) {
  if (input.size() < 4) {
    return input;
  }

  QByteArray data = input;
  QByteArray trailingNewline;

  // Some producers append the line ending as a raw byte, making the length odd.
  if ((data.size() % 2) == 1 &&
      (data.endsWith('\n') || data.endsWith('\r'))) {
    trailingNewline = data.right(1);
    data.chop(1);
  }
  if (data.size() < 4) {
    return input;
  }

  static const QByteArray leBom("\xFF\xFE", 2);
  static const QByteArray beBom("\xFE\xFF", 2);

  bool converted = false;
  QByteArray result;

  if (data.startsWith(leBom)) {
    bool ok = false;
    result = decodeUtf16(data.mid(2), QStringConverter::Utf16LE, ok);
    converted = ok;
  } else if (data.startsWith(beBom)) {
    bool ok = false;
    result = decodeUtf16(data.mid(2), QStringConverter::Utf16BE, ok);
    converted = ok;
  } else if ((data.size() % 2) == 0) {
    const int units = data.size() / 2;
    int evenNuls = 0;
    int oddNuls = 0;
    for (int i = 0; i < data.size(); i += 2) {
      if (data.at(i) == '\0') {
        ++evenNuls;
      }
      if (data.at(i + 1) == '\0') {
        ++oddNuls;
      }
    }

    // UTF-16LE has NULs in every second byte, and vice versa; requiring the
    // other lane to be almost NUL-free avoids matching binary data.
    QStringConverter::Encoding encoding;
    bool candidate = false;
    if (oddNuls >= units * 0.5 && evenNuls <= units * 0.1) {
      encoding = QStringConverter::Utf16LE;
      candidate = true;
    } else if (evenNuls >= units * 0.5 && oddNuls <= units * 0.1) {
      encoding = QStringConverter::Utf16BE;
      candidate = true;
    }

    if (candidate) {
      bool ok = false;
      result = decodeUtf16(data, encoding, ok);
      converted = ok;
    }
  }

  if (!converted) {
    return input;
  }

  if (!trailingNewline.isEmpty() && !result.endsWith(trailingNewline)) {
    result += trailingNewline;
  }
  return result;
}

QString normalizeString(const QString &text) {
  if (text.isEmpty() || !text.contains(QChar(0))) {
    return text;
  }
  return QString::fromUtf8(normalizeTextBytes(text.toUtf8()));
}

bool copyText(const QString &rawText, const QString &mimeType, CopyMode mode) {
  const QString text = normalizeString(rawText);
  const bool qtClipboard = setQtClipboardText(text);
  if (!waylandCopyAvailable()) {
    return qtClipboard;
  }

  if (mode == CopyMode::Synchronous) {
    QString error;
    const bool wayland =
        pipeToWaylandCopy(text.toUtf8(), mimeType, &error);
    if (!wayland) {
      qWarning().noquote() << "common-qt: wl-copy failed:" << error;
    }
    return qtClipboard || wayland;
  }

  clipboardCopyPool().start(new WaylandCopyTask(text.toUtf8(), mimeType));
  return true;
}

bool setText(const QString &text) {
  return copyText(text, QString::fromLatin1(kTextPlainUtf8), CopyMode::Synchronous);
}

bool copyBytes(const QByteArray &payload, const QString &mimeType,
               QString *error) {
  const QByteArray normalized =
      isTextMimeType(mimeType) ? normalizeTextBytes(payload) : payload;

  if (waylandCopyAvailable()) {
    QString helperError;
    const bool copied = pipeToWaylandCopy(normalized, mimeType, &helperError);
    if (!copied) {
      if (error) {
        *error = helperError;
      } else {
        qWarning().noquote() << "common-qt: wl-copy failed:" << helperError;
      }
    }
    return copied;
  }

  if (helpersSuppressed()) {
    if (error) {
      *error = QStringLiteral("the clipboard helper is disabled");
    }
    return false;
  }

  // X11 and other sessions: Qt's own clipboard owns the payload.
  auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
  if (!app) {
    if (error) {
      *error = QStringLiteral("no QGuiApplication clipboard is available");
    }
    return false;
  }
  auto *mimeData = new QMimeData;
  mimeData->setData(mimeType, normalized);
  QGuiApplication::clipboard()->setMimeData(mimeData);
  return true;
}

}
namespace Notification {

QDBusMessage notificationMessage(const QString &appName, const QString &title,
                                 const QString &body, const QString &icon) {
  QDBusMessage call = QDBusMessage::createMethodCall(
      QStringLiteral("org.freedesktop.Notifications"),
      QStringLiteral("/org/freedesktop/Notifications"),
      QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
  call << appName       // app_name
       << 0u            // replaces_id
       << icon          // app_icon
       << title         // summary
       << body          // body
       << QStringList{} // actions
       << QVariantMap{} // hints
       // -1 leaves the lifetime to the daemon, which is what KNotification's
       // CloseOnTimeout meant; a fixed timeout would override the user's setting.
       << -1;
  return call;
}

QStringList notifySendArguments(const QString &appName, const QString &title,
                                const QString &body, const QString &icon) {
  return {QStringLiteral("--app-name"), appName, QStringLiteral("--icon"), icon, title, body};
}

bool sendNotification(const QString &title, const QString &body,
                      const QString &icon) {
  if (helpersSuppressed()) {
    return false;
  }

  const QString appName = notificationAppName();
  // Test suites that provide a notify-send mock must bypass the session bus;
  // otherwise notifications escape directly to the user's desktop daemon.
  if (qEnvironmentVariableIsSet("COMMON_UI_FORCE_NOTIFICATION_HELPER")) {
    return postNotificationThroughHelper(title, body, icon, appName);
  }

  if (postNotificationThroughBus(title, body, icon, appName)) {
    return true;
  }
  return postNotificationThroughHelper(title, body, icon, appName);
}

}
}
