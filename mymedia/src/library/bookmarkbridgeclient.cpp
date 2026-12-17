#include "library/bookmarkbridgeclient.h"

#include <common-qt/prelude.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QTimer>
#include <QUuid>

#include <unistd.h>

#include <utility>

namespace {

QString readString(const QJsonObject &object, const char *key) {
  return object.value(QLatin1String(key)).toString();
}

CommonUi::BookmarkItem bookmarkFromJson(const QJsonObject &object, const QString &profileId) {
  CommonUi::BookmarkItem bookmark;
  bookmark.title = readString(object, "title");
  bookmark.url = readString(object, "url");
  bookmark.folderPath = readString(object, "folder_path");
  bookmark.titleLower = bookmark.title.toCaseFolded();
  bookmark.urlLower = bookmark.url.toCaseFolded();
  bookmark.folderLower = bookmark.folderPath.toCaseFolded();
  bookmark.dateAdded =
      static_cast<qint64>(object.value(QStringLiteral("date_added_ms")).toDouble());
  bookmark.dateLastUsed =
      static_cast<qint64>(object.value(QStringLiteral("date_last_used_ms")).toDouble());
  bookmark.id = readString(object, "id");
  bookmark.parentId = readString(object, "parent_id");
  bookmark.profileId = profileId;
  const QJsonValue syncing = object.value(QStringLiteral("syncing"));
  bookmark.syncingKnown = syncing.isBool();
  bookmark.syncing = syncing.toBool();
  const QJsonValue unmodifiable = object.value(QStringLiteral("unmodifiable"));
  const QJsonValue unmodifiableKnown = object.value(QStringLiteral("unmodifiable_known"));
  bookmark.unmodifiableKnown = unmodifiableKnown.isBool()
                                   ? unmodifiableKnown.toBool()
                                   : (unmodifiable.isString() || unmodifiable.isBool());
  bookmark.unmodifiable = unmodifiable.toString() == QLatin1String("managed") ||
                          (unmodifiable.isBool() && unmodifiable.toBool());
  bookmark.folderType = object.value(QStringLiteral("folder_type")).toString();
  return bookmark;
}

} // namespace

BookmarkBridgeClient::BookmarkBridgeClient(QObject *parent) : QObject(parent) {
  m_socket = new QLocalSocket(this);
  m_reconnectTimer = new QTimer(this);
  m_reconnectTimer->setSingleShot(true);
  m_reconnectTimer->setInterval(1000);
  connect(m_reconnectTimer, &QTimer::timeout, this, &BookmarkBridgeClient::tryConnect);
  connect(m_socket, &QLocalSocket::connected, this, &BookmarkBridgeClient::onConnected);
  connect(m_socket, &QLocalSocket::disconnected, this, &BookmarkBridgeClient::onDisconnected);
  connect(m_socket, &QLocalSocket::readyRead, this, &BookmarkBridgeClient::onReadyRead);
  connect(m_socket, &QLocalSocket::errorOccurred, this, [this](QLocalSocket::LocalSocketError) {
    if (!m_reconnectTimer->isActive())
      m_reconnectTimer->start();
  });
}

BookmarkBridgeClient::~BookmarkBridgeClient() {
  m_reconnectTimer->stop();
  m_socket->disconnect(this);
  m_socket->abort();
}

void BookmarkBridgeClient::start() {
  tryConnect();
}

QString BookmarkBridgeClient::socketPath() {
  const QByteArray override = qgetenv("WATCHERS_MEDIA_SOCK");
  if (!override.isEmpty())
    return QString::fromUtf8(override);
  const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
  if (!runtime.isEmpty())
    return QString::fromUtf8(runtime) + QStringLiteral("/watchers-media.sock");
  return QStringLiteral("/tmp/watchers-media-%1.sock").arg(static_cast<qint64>(::getuid()));
}

void BookmarkBridgeClient::tryConnect() {
  if (m_socket->state() != QLocalSocket::UnconnectedState)
    return;
  m_socket->connectToServer(socketPath());
}

void BookmarkBridgeClient::onConnected() {
  m_daemonConnected = true;
  // Session IDs are scoped to one daemon process. A daemon restart begins a
  // new connection generation and may legitimately restart its counter.
  m_sessionId = 0;
  const QByteArray hello =
      QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                                {QStringLiteral("role"), QStringLiteral("client")},
                                {QStringLiteral("subscribe"), true}})
          .toJson(QJsonDocument::Compact) +
      '\n';
  if (m_socket->write(hello) != hello.size()) {
    m_socket->abort();
    return;
  }
  m_socket->flush();
  emit connectionChanged();
}

void BookmarkBridgeClient::onDisconnected() {
  m_daemonConnected = false;
  m_browserConnected = false;
  m_sessionId = 0;
  m_readBuffer.clear();
  emit connectionChanged();
  if (!m_reconnectTimer->isActive())
    m_reconnectTimer->start();
}

void BookmarkBridgeClient::onReadyRead() {
  m_readBuffer.append(m_socket->readAll());
  if (m_readBuffer.size() > 64 * 1024 * 1024) {
    m_socket->abort();
    return;
  }
  while (true) {
    const qsizetype newline = m_readBuffer.indexOf('\n');
    if (newline < 0)
      break;
    const QByteArray line = m_readBuffer.left(newline).trimmed();
    m_readBuffer.remove(0, newline + 1);
    if (!line.isEmpty())
      handleMessage(line);
  }
}

void BookmarkBridgeClient::handleMessage(const QByteArray &line) {
  QJsonParseError error{};
  const QJsonDocument document = QJsonDocument::fromJson(line, &error);
  if (error.error != QJsonParseError::NoError || !document.isObject())
    return;
  const QJsonObject root = document.object();
  const QString type = root.value(QStringLiteral("type")).toString();

  if (type == QLatin1String("bookmarks_snapshot")) {
    const bool browserConnected = root.value(QStringLiteral("bridge_connected")).toBool();
    const bool initialized = root.value(QStringLiteral("initialized")).toBool();
    const QString profileId = root.value(QStringLiteral("profile_id")).toString();
    const quint64 revision = static_cast<quint64>(
        root.value(QStringLiteral("revision")).toDouble());
    const quint64 sessionId = static_cast<quint64>(
        root.value(QStringLiteral("session_id")).toDouble());
    const QJsonArray bookmarks = root.value(QStringLiteral("bookmarks")).toArray();
    const bool newerSession = sessionId != 0 && sessionId != m_sessionId;
    const bool sameProfile = profileId == m_profileId;
    const bool olderSameProfileSnapshot = sameProfile && revision < m_snapshotRevision;
    const bool olderSameProfileSession = sameProfile && m_sessionId != 0 &&
                                         sessionId != 0 && sessionId < m_sessionId;
    const bool acceptable = initialized && !profileId.isEmpty() && !olderSameProfileSnapshot &&
                            !olderSameProfileSession &&
                            (browserConnected || (sameProfile && revision >= m_snapshotRevision)) &&
                            (newerSession || !sameProfile || revision >= m_snapshotRevision);
    if (acceptable) {
      m_bookmarks.clear();
      for (const QJsonValue &value : bookmarks) {
        if (!value.isObject())
          continue;
        CommonUi::BookmarkItem bookmark = bookmarkFromJson(value.toObject(), profileId);
        if (!bookmark.id.isEmpty() && !bookmark.url.isEmpty())
          m_bookmarks.append(std::move(bookmark));
      }
      m_profileId = profileId;
      m_snapshotRevision = revision;
      m_sessionId = sessionId;
      m_hasSnapshot = true;
    }
    m_browserConnected = browserConnected && initialized && profileId == m_profileId;
    emit snapshotChanged();
    emit connectionChanged();
    return;
  }

  if (type == QLatin1String("bookmarks_result")) {
    BookmarkBridgeBatchResult batch;
    batch.requestId = root.value(QStringLiteral("request_id")).toString();
    batch.profileId = root.value(QStringLiteral("profile_id")).toString();
    batch.sessionId = static_cast<quint64>(root.value(QStringLiteral("session_id")).toDouble());
    if (batch.requestId.isEmpty() || batch.profileId.isEmpty() || batch.sessionId == 0)
      return;
    for (const QJsonValue &value : root.value(QStringLiteral("results")).toArray()) {
      if (!value.isObject())
        continue;
      const auto result = BookmarkBridge::Result::fromJson(value.toObject());
      if (result && result->profileId == batch.profileId)
        batch.results.append(*result);
    }
    emit resultsReady(batch);
  }
}

QString BookmarkBridgeClient::apply(const QString &profileId, quint64 sessionId,
                                    const QList<BookmarkBridge::Operation> &operations) {
  if (!m_daemonConnected || !m_browserConnected || profileId.isEmpty() || sessionId == 0 ||
      profileId != m_profileId || sessionId != m_sessionId || operations.isEmpty() ||
      operations.size() > 100)
    return {};

  QJsonArray encoded;
  for (const BookmarkBridge::Operation &operation : operations) {
    if (operation.profileId != profileId || !operation.isValid())
      return {};
    encoded.append(operation.toJson());
  }

  const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  const QByteArray line =
      QJsonDocument(QJsonObject{{QStringLiteral("type"), QStringLiteral("bookmarks_apply")},
                                {QStringLiteral("request_id"), requestId},
                                {QStringLiteral("profile_id"), profileId},
                                {QStringLiteral("session_id"), static_cast<double>(sessionId)},
                                {QStringLiteral("operations"), encoded}})
          .toJson(QJsonDocument::Compact) +
      '\n';
  if (m_socket->write(line) != line.size()) {
    m_socket->abort();
    return {};
  }
  m_socket->flush();
  return requestId;
}
