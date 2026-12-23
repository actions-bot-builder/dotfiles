#include "NativeClipboard.h"

#include <common-qt/browser_launcher.h>

#include <QClipboard>
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QFileInfo>
#include <QGuiApplication>
#include <QMimeData>
#include <QProcess>
#include <QStandardPaths>
#include <QRunnable>
#include <QLoggingCategory>
#include <QStringConverter>

#include <algorithm>

namespace {
Q_LOGGING_CATEGORY(logNativeClipboard, "commonui.qml.clipboard")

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

QByteArray decodeUtf16(const QByteArray &data, QStringConverter::Encoding encoding, bool &ok) {
    QStringDecoder decoder(encoding);
    const QString text = decoder.decode(data);
    ok = !decoder.hasError() && looksLikeText(text);
    return ok ? text.toUtf8() : QByteArray();
}

QByteArray normalizeTextBytes(const QByteArray &input) {
    if (input.size() < 4) {
        return input;
    }

    QByteArray data = input;
    QByteArray trailingNewline;
    if ((data.size() % 2) == 1 && (data.endsWith('\n') || data.endsWith('\r'))) {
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

bool helpersSuppressed() {
    if (qEnvironmentVariableIsSet("COMMON_UI_NO_CLIPBOARD_HELPER")) {
        return true;
    }
    if (qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER")) {
        return false;
    }
    return CommonUi::externalLaunchSuppressed();
}

bool waylandSession() {
    const QString platform = QGuiApplication::platformName();
    return platform == QLatin1String("wayland") || platform.startsWith(QLatin1String("wayland-")) ||
           !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
}

bool clipboardHelperUsable() {
    if (helpersSuppressed()) {
        return false;
    }
    if (!waylandSession() && !qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER")) {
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
                *error = QStringLiteral("%1 exited with %2").arg(program).arg(helper.exitCode());
            }
        }
        return false;
    }
    if (error) {
        error->clear();
    }
    return true;
}

bool systemdClipboardHandoffAvailable() {
    if (qEnvironmentVariableIsSet("COMMON_UI_FORCE_CLIPBOARD_HELPER") ||
        qEnvironmentVariableIsSet("COMMON_UI_DISABLE_SYSTEMD_CLIPBOARD")) {
        return false;
    }
    static const bool available = [] {
        if (QStandardPaths::findExecutable(QStringLiteral("systemd-run")).isEmpty()) {
            return false;
        }
        const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
        return !runtime.isEmpty() && QFileInfo::exists(runtime + QStringLiteral("/systemd/private"));
    }();
    return available;
}

bool pipeToWaylandCopy(const QByteArray &payload, const QString &mimeType, QString *error = nullptr) {
    const QString wlCopy = QStandardPaths::findExecutable(QStringLiteral("wl-copy"));
    if (wlCopy.isEmpty()) {
        if (error) {
            *error = QStringLiteral("wl-copy was not found in PATH");
        }
        return false;
    }
    const QStringList wlCopyArgs{QStringLiteral("--type"), mimeType};

    if (systemdClipboardHandoffAvailable()) {
        static quint64 counter = 0;
        const QString unitName = QStringLiteral("commonui-qml-clipboard-%1-%2")
                                     .arg(QCoreApplication::applicationPid())
                                     .arg(counter++);
        const QStringList systemdArgs{
            QStringLiteral("--user"), QStringLiteral("--pipe"), QStringLiteral("--quiet"),
            QStringLiteral("--collect"), QStringLiteral("--unit=%1").arg(unitName),
            QStringLiteral("--property=KillMode=none"), QStringLiteral("--"), wlCopy,
            QStringLiteral("--type"), mimeType};
        QString systemdError;
        if (runClipboardCommand(QStringLiteral("systemd-run"), systemdArgs, payload, &systemdError)) {
            if (error) {
                error->clear();
            }
            return true;
        }
        qCWarning(logNativeClipboard) << "systemd clipboard hand-off failed:" << systemdError
                                      << "- retrying wl-copy directly";
    }
    return runClipboardCommand(wlCopy, wlCopyArgs, payload, error);
}

QString appName() {
    const QString name = QCoreApplication::applicationName();
    return name.isEmpty() ? QStringLiteral("CommonUi") : name;
}

bool postNotificationThroughBus(const QString &title, const QString &body, const QString &icon) {
    const QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusConnectionInterface *busInterface = bus.interface();
    if (!bus.isConnected() || !busInterface) {
        return false;
    }
    const QDBusReply<bool> registered = busInterface->isServiceRegistered(
        QStringLiteral("org.freedesktop.Notifications"));
    if (!registered.isValid() || !registered.value()) {
        return false;
    }

    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("/org/freedesktop/Notifications"),
        QStringLiteral("org.freedesktop.Notifications"), QStringLiteral("Notify"));
    call << appName() << 0u << icon << title << body << QStringList{} << QVariantMap{} << -1;
    return bus.send(call);
}

bool postNotificationThroughHelper(const QString &title, const QString &body, const QString &icon) {
    const QString helper = QStandardPaths::findExecutable(QStringLiteral("notify-send"));
    if (helper.isEmpty()) {
        return false;
    }
    return QProcess::startDetached(helper,
                                  {QStringLiteral("--app-name"), appName(), QStringLiteral("--icon"),
                                   icon, title, body});
}
} // namespace

NativeClipboard::NativeClipboard(QObject *parent) : QObject(parent) {
    m_pool.setMaxThreadCount(1);
}

NativeClipboard::~NativeClipboard() {
    m_pool.waitForDone(3000);
}

bool NativeClipboard::copyText(const QString &text, const QString &mimeType) {
    auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    const bool qtClipboard = app != nullptr;
    if (qtClipboard) {
        QGuiApplication::clipboard()->setText(text);
    }
    if (!clipboardHelperUsable()) {
        return qtClipboard;
    }

    const QString selectedMime = mimeType.isEmpty() ? QStringLiteral("text/plain;charset=utf-8") : mimeType;
    m_pool.start(QRunnable::create([text, selectedMime] {
        QString error;
        if (!pipeToWaylandCopy(text.toUtf8(), selectedMime, &error)) {
            qCWarning(logNativeClipboard).noquote() << "wl-copy failed:" << error;
        }
    }));
    return true;
}

bool NativeClipboard::copyBytes(const QByteArray &payload, const QString &mimeType) {
    const QByteArray normalized = mimeType.startsWith(QStringLiteral("text/"), Qt::CaseInsensitive)
                                     ? normalizeTextBytes(payload)
                                     : payload;

    if (clipboardHelperUsable()) {
        QString error;
        if (!pipeToWaylandCopy(normalized, mimeType, &error)) {
            qCWarning(logNativeClipboard).noquote() << "wl-copy failed:" << error;
            return false;
        }
        return true;
    }

    if (helpersSuppressed()) {
        return false;
    }
    if (!qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        return false;
    }

    auto *mimeData = new QMimeData;
    mimeData->setData(mimeType, normalized);
    QGuiApplication::clipboard()->setMimeData(mimeData);
    return true;
}

bool NativeClipboard::sendNotification(const QString &title, const QString &body, const QString &icon) {
    if (helpersSuppressed()) {
        return false;
    }
    return postNotificationThroughBus(title, body, icon) ||
           postNotificationThroughHelper(title, body, icon);
}
