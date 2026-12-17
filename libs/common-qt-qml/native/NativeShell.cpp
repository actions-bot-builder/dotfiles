#include "NativeShell.h"

#include <common-qt/browser_launcher.h>
#include <common-qt/desktop_entry.h>
#include <common-qt/desktop_launch.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <optional>

namespace {
QString expandHome(const QString &path) {
    if (path == QLatin1String("~")) {
        return QDir::homePath();
    }
    if (path.startsWith(QLatin1String("~/"))) {
        return QDir::homePath() + path.mid(1);
    }
    return path;
}

QString expandedUserPath(const QString &rawPath) {
    QString path = QDir::fromNativeSeparators(rawPath.trimmed());
    if (path.isEmpty()) {
        return {};
    }
    if (path.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
        const QString local = QUrl(path).toLocalFile();
        if (!local.isEmpty()) {
            path = local;
        }
    }
    return expandHome(path);
}

QString cleanCanonical(const QString &path) {
    if (path.trimmed().isEmpty()) {
        return {};
    }
    const QString cleaned = QDir::cleanPath(path.trimmed());
    if (cleaned.isEmpty()) {
        return {};
    }
    const QFileInfo info(cleaned);
    if (info.exists()) {
        const QString canonical = info.canonicalFilePath();
        if (!canonical.isEmpty()) {
            return canonical;
        }
    }
    return cleaned;
}

QString displayPath(const QString &absolutePath, bool usesHomeShorthand) {
    if (!usesHomeShorthand) {
        return QDir::toNativeSeparators(absolutePath);
    }
    const QString home = QDir::homePath();
    if (absolutePath == home) {
        return QStringLiteral("~");
    }
    if (absolutePath.startsWith(home + QLatin1Char('/'))) {
        return QDir::toNativeSeparators(QStringLiteral("~") + absolutePath.mid(home.size()));
    }
    return QDir::toNativeSeparators(absolutePath);
}


} // namespace

NativeShell::NativeShell(QObject *parent) : QObject(parent) {}

QString NativeShell::environmentVariable(const QString &name) const {
    return QProcessEnvironment::systemEnvironment().value(name);
}

QStringList NativeShell::applicationsDirectories() const {
    if (!m_applicationsDirectoriesForTesting.isEmpty()) {
        return m_applicationsDirectoriesForTesting;
    }
    return QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
}

void NativeShell::setApplicationsDirectoriesForTesting(const QStringList &directories) {
    m_applicationsDirectoriesForTesting = directories;
}

void NativeShell::setProcessStarterForTesting(ProcessStarter starter) {
    m_processStarterForTesting = std::move(starter);
}

QStringList NativeShell::completePath(const QString &prefix) const {
    if (prefix.isEmpty()) {
        return {};
    }

    const QString typed = QDir::fromNativeSeparators(prefix);
    const bool usesHomeShorthand = typed.startsWith(QLatin1Char('~'));
    const QString expanded = expandHome(typed);
    const int separator = expanded.lastIndexOf(QLatin1Char('/'));

    QString directory;
    QString namePrefix;
    if (separator < 0) {
        directory = QDir::currentPath();
        namePrefix = expanded;
    } else {
        directory = expanded.left(separator + 1);
        namePrefix = expanded.mid(separator + 1);
    }
    if (directory.isEmpty()) {
        directory = QDir::currentPath();
    }

    const QDir dir(directory);
    if (!dir.exists()) {
        return {};
    }
    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    QStringList candidates;
    candidates.reserve(entries.size());
    for (const QFileInfo &entry : entries) {
        const QString name = entry.fileName();
        if (!name.startsWith(namePrefix, Qt::CaseInsensitive)) {
            continue;
        }
        QString candidate = dir.cleanPath(dir.absoluteFilePath(name));
        if (entry.isDir() && !candidate.endsWith(QLatin1Char('/'))) {
            candidate += QLatin1Char('/');
        }
        candidates.append(displayPath(candidate, usesHomeShorthand));
    }
    return candidates;
}

QVariantMap NativeShell::validatePath(const QString &path, const QString &kind) const {
    const QString normalizedKind = kind.trimmed().toLower();
    QVariantMap result{{QStringLiteral("inputPath"), path},
                       {QStringLiteral("expandedPath"), QString()},
                       {QStringLiteral("exists"), false},
                       {QStringLiteral("isFile"), false},
                       {QStringLiteral("isDirectory"), false},
                       {QStringLiteral("valid"), false},
                       {QStringLiteral("error"), QString()}};
    if (normalizedKind != QLatin1String("file") && normalizedKind != QLatin1String("directory") &&
        normalizedKind != QLatin1String("either")) {
        result.insert(QStringLiteral("error"), QStringLiteral("Path kind must be file, directory, or either"));
        return result;
    }

    const QString expanded = cleanCanonical(expandedUserPath(path));
    result.insert(QStringLiteral("expandedPath"), QDir::toNativeSeparators(expanded));
    if (expanded.isEmpty()) {
        result.insert(QStringLiteral("error"), QStringLiteral("Path is empty"));
        return result;
    }

    const QFileInfo info(expanded);
    const bool exists = info.exists();
    const bool isFile = exists && info.isFile();
    const bool isDirectory = exists && info.isDir();
    result.insert(QStringLiteral("exists"), exists);
    result.insert(QStringLiteral("isFile"), isFile);
    result.insert(QStringLiteral("isDirectory"), isDirectory);

    const bool expectedType = normalizedKind == QLatin1String("either")
                                  ? (isFile || isDirectory)
                                  : normalizedKind == QLatin1String("directory") ? isDirectory : isFile;
    result.insert(QStringLiteral("valid"), expectedType);
    if (!exists) {
        result.insert(QStringLiteral("error"), QStringLiteral("Path does not exist"));
    } else if (!expectedType) {
        const QString expected = normalizedKind == QLatin1String("directory")
                                     ? QStringLiteral("directory")
                                     : QStringLiteral("file");
        result.insert(QStringLiteral("error"), QStringLiteral("Expected an existing %1").arg(expected));
    }
    return result;
}

QVariantList NativeShell::listDirectory(const QString &path) const {
    const QString expanded = expandedUserPath(path);
    if (expanded.trimmed().isEmpty()) {
        return {};
    }
    const QString lexical = QDir::cleanPath(expanded.trimmed());
    const QFileInfo directoryInfo(lexical);
    if (directoryInfo.isSymLink()) {
        return {};
    }
    const QString directory = cleanCanonical(lexical);
    const QDir dir(directory);
    if (!dir.exists()) {
        return {};
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    QVariantList result;
    result.reserve(entries.size());
    for (const QFileInfo &entry : entries) {
        result.append(QVariantMap{{QStringLiteral("name"), entry.fileName()},
                                  {QStringLiteral("path"), QDir::toNativeSeparators(entry.absoluteFilePath())},
                                  {QStringLiteral("isDirectory"), entry.isDir()},
                                  {QStringLiteral("isFile"), entry.isFile()},
                                  {QStringLiteral("isSymbolicLink"), entry.isSymLink()}});
    }
    return result;
}

bool NativeShell::openFile(const QString &path) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
        return false;
    }

    const QFileInfo target(clean);
    if (!target.exists()) {
        return false;
    }
    return QDesktopServices::openUrl(QUrl::fromLocalFile(target.absoluteFilePath()));
}

bool NativeShell::openWithDialog(const QString &path) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty()) {
        return true;
    }

    // This plugin has no QWidget chooser to present, including in offscreen
    // sessions. False is the QML host's signal to open its own Quick chooser.
    if (CommonUi::externalLaunchSuppressed()) {
        return false;
    }

    if (!QFileInfo::exists(clean)) {
        return false;
    }

    // The native C++ API's chooser is a QWidget QMenu. The QML plugin has no
    // QWidget parent or equivalent desktop chooser, so false asks the host to
    // present its own Quick chooser.
    return false;
}

QVariantList NativeShell::openWithApplications(const QString &path) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty() || !QFileInfo(clean).isFile()) {
        return {};
    }
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(clean, QMimeDatabase::MatchDefault);
    if (!mime.isValid()) {
        return {};
    }
    const QList<CommonUi::DesktopEntry::Application> applications =
        CommonUi::DesktopEntry::applicationsForMime(applicationsDirectories(), mime);
    QVariantList result;
    result.reserve(applications.size());
    for (const CommonUi::DesktopEntry::Application &application : applications) {
        result.append(QVariantMap{{QStringLiteral("desktopId"), application.desktopId},
                                  {QStringLiteral("name"), application.name},
                                  {QStringLiteral("icon"), application.icon}});
    }
    return result;
}
bool NativeShell::openWithApplication(const QString &path, const QString &desktopId) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty() || !QFileInfo(clean).isFile() || desktopId.isEmpty()) {
        return false;
    }
    const QMimeType mime = QMimeDatabase().mimeTypeForFile(clean, QMimeDatabase::MatchDefault);
    if (!mime.isValid()) {
        return false;
    }
    std::optional<CommonUi::DesktopEntry::Application> selected;
    for (const CommonUi::DesktopEntry::Application &application :
         CommonUi::DesktopEntry::applicationsForMime(applicationsDirectories(), mime)) {
        if (application.desktopId == desktopId) {
            selected = application;
            break;
        }
    }
    if (!selected) {
        return false;
    }

    CommonUi::DesktopEntry::Invocation invocation;
    if (!CommonUi::DesktopEntry::makeInvocation(*selected, clean, &invocation)) {
        return false;
    }
    if (!m_processStarterForTesting && CommonUi::externalLaunchSuppressed()) {
        return false;
    }

    const QString workingDirectory = QFileInfo(clean).absolutePath();
    if (m_processStarterForTesting) {
        return m_processStarterForTesting(invocation.program, invocation.arguments,
                                          workingDirectory);
    }
    return QProcess::startDetached(invocation.program, invocation.arguments, workingDirectory);
}
void NativeShell::openUrlInBrowser(const QString &url, const QString &preferredBrowser) const {
    CommonUi::openUrlInBrowser(url, preferredBrowser);
}

void NativeShell::revealInFileManager(const QString &path) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
        return;
    }

    const QFileInfo target(clean);
    if (!target.exists()) {
        return;
    }
    if (target.isDir()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(target.absoluteFilePath()));
        return;
    }
    if (!CommonUi::DesktopLaunch::selectInFileManager(target.absoluteFilePath())) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(target.absolutePath()));
    }
}

bool NativeShell::openFolderInFileManager(const QString &path) const {
    const QString clean = cleanCanonical(expandedUserPath(path));
    if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
        return false;
    }

    const QFileInfo target(clean);
    if (!target.exists() || !target.isDir()) {
        return false;
    }

    const QUrl url = QUrl::fromLocalFile(target.absoluteFilePath());
    const QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        // ShowFolders is the FileManager1 call that opens directories as tabs in
        // an already running Dolphin; ShowItems would only select the entry in
        // its parent folder.
        QDBusMessage call = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.FileManager1"),
            QStringLiteral("/org/freedesktop/FileManager1"),
            QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowFolders"));
        call << QStringList{url.toString()} << QString();
        if (bus.call(call, QDBus::Block, 2000).type() == QDBusMessage::ReplyMessage) {
            return true;
        }
    }

    return QDesktopServices::openUrl(url);
}

bool NativeShell::openTerminal(const QString &workingDirectory, const QString &command) const {
    if (CommonUi::externalLaunchSuppressed()) {
        return false;
    }
    const QString directory = workingDirectory.isEmpty()
                                  ? QString()
                                  : QDir::toNativeSeparators(cleanCanonical(expandedUserPath(workingDirectory)));
    for (const QString &candidate : CommonUi::DesktopLaunch::terminalCandidates()) {
        const QString program = QStandardPaths::findExecutable(candidate);
        if (program.isEmpty()) {
            continue;
        }
        const CommonUi::DesktopLaunch::TerminalInvocation terminal =
            CommonUi::DesktopLaunch::terminalInvocation(program, directory, command);
        if (QProcess::startDetached(terminal.program, terminal.arguments, directory)) {
            return true;
        }
    }
    return false;
}
bool NativeShell::runDetachedShellCommand(const QString &command,
                                         const QString &workingDirectory) const {
    if (command.trimmed().isEmpty() || CommonUi::externalLaunchSuppressed()) {
        return false;
    }

    const QString directory = workingDirectory.isEmpty()
                                  ? QString()
                                  : QDir::toNativeSeparators(
                                        cleanCanonical(expandedUserPath(workingDirectory)));
    return QProcess::startDetached(QStringLiteral("sh"),
                                   {QStringLiteral("-c"), command}, directory);
}

bool NativeShell::copyShellQuoted(const QStringList &paths) {
    QStringList quoted;
    quoted.reserve(paths.size());
    for (const QString &path : paths) {
        quoted.append(CommonUi::DesktopLaunch::shellQuote(path));
    }
    return m_clipboard.copyText(quoted.join(QLatin1Char('\n')));
}
bool NativeShell::copyFilePaths(const QStringList &paths) {
    return m_clipboard.copyText(paths.join(QLatin1Char('\n')));
}

QVariantMap NativeShell::moveToTrash(const QStringList &paths) const {
    QStringList trashed;
    QStringList failures;
    for (const QString &path : paths) {
        QString errorPath;
        if (QFile::moveToTrash(expandedUserPath(path), &errorPath)) {
            trashed.append(path);
            continue;
        }

        QString reason = QStringLiteral("could not move the file to the trash");
        if (!QFileInfo::exists(expandedUserPath(path))) {
            reason = QStringLiteral("file does not exist");
        } else if (!errorPath.isEmpty() && errorPath != path) {
            reason = QStringLiteral("could not trash %1").arg(errorPath);
        }
        failures.append(QStringLiteral("%1: %2").arg(path, reason));
    }
    return {{QStringLiteral("trashed"), trashed}, {QStringLiteral("failures"), failures}};
}
