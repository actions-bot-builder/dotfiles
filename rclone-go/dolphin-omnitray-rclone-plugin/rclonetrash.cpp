// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonetrash.h"

#include "rclonelinks.h"

#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMap>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>

namespace {

constexpr int kProcessStartTimeoutMs = 5000;
constexpr int kTrashListTimeoutMs = 120000;
constexpr int kAboutTimeoutMs = 30000;
constexpr int kHttpTimeoutMs = 30000;
constexpr int kMaxPages = 1000;

struct ProcessResult {
  bool started = false;
  bool finished = false;
  int exitCode = -1;
  QProcess::ExitStatus exitStatus = QProcess::CrashExit;
  QString standardOutput;
  QString standardError;
  QString startError;
};

ProcessResult runProcess(const QString &program, const QStringList &arguments,
                         int timeoutMs) {
  ProcessResult result;
  QProcess process;
  process.start(program, arguments);
  if (!process.waitForStarted(kProcessStartTimeoutMs)) {
    result.startError = process.errorString();
    return result;
  }
  result.started = true;
  result.finished = process.waitForFinished(timeoutMs);
  if (!result.finished) {
    process.kill();
    process.waitForFinished(1000);
  }
  result.exitStatus = process.exitStatus();
  result.exitCode = process.exitCode();
  result.standardOutput =
      QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
  result.standardError =
      QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
  return result;
}

QString stripTrailingSlash(QString value) {
  while (value.endsWith(QLatin1Char('/'))) {
    value.chop(1);
  }
  return value;
}

QString configuredEndpoint(const char *envName, const QString &fallback) {
  const QString overrideValue = qEnvironmentVariable(envName).trimmed();
  const QString endpoint =
      overrideValue.isEmpty() ? fallback : overrideValue;
  return stripTrailingSlash(endpoint);
}

QMap<QString, QString> readRcloneSection(const QString &configPath,
                                         const QString &remoteName) {
  QMap<QString, QString> values;
  if (configPath.isEmpty() || remoteName.trimmed().isEmpty()) {
    return values;
  }
  QFile file(configPath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return values;
  }
  bool inSection = false;
  while (!file.atEnd()) {
    QString line = QString::fromUtf8(file.readLine());
    if (line.endsWith(QLatin1Char('\n'))) {
      line.chop(1);
    }
    if (line.endsWith(QLatin1Char('\r'))) {
      line.chop(1);
    }
    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#')) ||
        trimmed.startsWith(QLatin1Char(';'))) {
      continue;
    }
    if (trimmed.startsWith(QLatin1Char('[')) &&
        trimmed.endsWith(QLatin1Char(']'))) {
      inSection =
          trimmed.mid(1, trimmed.size() - 2).trimmed() == remoteName.trimmed();
      continue;
    }
    if (!inSection) {
      continue;
    }
    const qsizetype equals = line.indexOf(QLatin1Char('='));
    if (equals <= 0) {
      continue;
    }
    const QString key = line.left(equals).trimmed().toLower();
    const QString value = line.mid(equals + 1).trimmed();
    values.insert(key, value);
  }
  return values;
}

qint64 jsonInteger(const QJsonValue &value, qint64 fallback = -1) {
  if (value.isDouble()) {
    return static_cast<qint64>(value.toDouble());
  }
  if (value.isString()) {
    bool ok = false;
    const qint64 parsed = value.toString().trimmed().toLongLong(&ok);
    if (ok) {
      return parsed;
    }
  }
  return fallback;
}

QString jsonIdString(const QJsonValue &value) {
  if (value.isString()) {
    return value.toString().trimmed();
  }
  if (value.isDouble()) {
    return QString::number(static_cast<qint64>(value.toDouble()));
  }
  return {};
}

QString pcloudOAuthMessage() {
  return QStringLiteral(
      "pCloud trash endpoints reject OAuth tokens (result 1000) and only "
      "accept a username/password session. Google/OAuth accounts have no "
      "pCloud password for this; use the pCloud web client. Accounts with a "
      "pCloud password can set username and obscured password in the rclone "
      "remote's advanced options (obscured password is the output of "
      "`rclone obscure <password>`, not your Google password).");
}

QString oauthAccessToken(const QMap<QString, QString> &section,
                         QString *error) {
  const QString tokenText = section.value(QStringLiteral("token")).trimmed();
  if (tokenText.isEmpty()) {
    if (error) {
      *error = QStringLiteral(
          "The rclone config section has no OAuth token.");
    }
    return {};
  }
  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(tokenText.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (error) {
      *error = QStringLiteral("Could not parse the OAuth token in the rclone "
                              "config.");
    }
    return {};
  }
  const QString token =
      doc.object().value(QStringLiteral("access_token")).toString().trimmed();
  if (token.isEmpty()) {
    if (error) {
      *error = QStringLiteral(
          "The OAuth token in the rclone config has no access_token.");
    }
    return {};
  }
  return token;
}

bool refreshRcloneToken(const RcloneTrash::RemoteTarget &target,
                        const QString &remoteName, QString *error) {
  if (target.rcloneConfig.isEmpty()) {
    if (error) {
      *error = QStringLiteral(
          "Cannot refresh the OAuth token without an rclone config path.");
    }
    return false;
  }
  const QStringList args{
      QStringLiteral("--config"), target.rcloneConfig, QStringLiteral("lsd"),
      remoteName + QLatin1Char(':'), QStringLiteral("--max-depth"),
      QStringLiteral("1")};
  const ProcessResult result = runProcess(RcloneLinks::rcloneBinaryPath(), args,
                                          kAboutTimeoutMs);
  if (!result.started) {
    if (error) {
      *error = QStringLiteral("Could not run rclone to refresh the token: %1")
                   .arg(result.startError);
    }
    return false;
  }
  if (!result.finished || result.exitStatus != QProcess::NormalExit ||
      result.exitCode != 0) {
    if (error) {
      *error = !result.standardError.isEmpty()
                   ? result.standardError
                   : QStringLiteral(
                         "rclone could not refresh the OAuth token.");
    }
    return false;
  }
  return true;
}

struct HttpResponse {
  int status = 0;
  QByteArray body;
  QString error;
};

HttpResponse httpRequest(
    const QByteArray &method, const QUrl &url,
    const QList<QPair<QByteArray, QByteArray>> &headers,
    const QByteArray &body = QByteArray()) {
  HttpResponse response;
  QNetworkAccessManager manager;
  QNetworkRequest request(url);
  request.setTransferTimeout(kHttpTimeoutMs);
  for (const auto &header : headers) {
    request.setRawHeader(header.first, header.second);
  }

  QNetworkReply *reply = nullptr;
  if (method == QByteArrayLiteral("POST")) {
    reply = manager.post(request, body);
  } else {
    reply = manager.get(request);
  }

  QEventLoop loop;
  QTimer timeout;
  timeout.setSingleShot(true);
  bool timedOut = false;
  QObject::connect(reply, &QNetworkReply::finished, &loop,
                   &QEventLoop::quit);
  QObject::connect(&timeout, &QTimer::timeout, &loop, [&]() {
    timedOut = true;
    loop.quit();
  });
  timeout.start(kHttpTimeoutMs + 1000);
  loop.exec();

  if (timedOut && !reply->isFinished()) {
    reply->abort();
    response.error = QStringLiteral("Request timed out.");
    reply->deleteLater();
    return response;
  }

  response.status =
      reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  response.body = reply->readAll();
  if (reply->error() != QNetworkReply::NoError && response.status == 0) {
    response.error = reply->errorString();
  }
  reply->deleteLater();
  return response;
}

QString jsonApiError(const QByteArray &body, int status) {
  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(body, &parseError);
  if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
    const QJsonObject object = doc.object();
    for (const char *key :
         {"message", "error_summary", "error_description"}) {
      const QString message =
          object.value(QLatin1String(key)).toString().trimmed();
      if (!message.isEmpty()) {
        return message;
      }
    }
    const QJsonValue errorValue = object.value(QStringLiteral("error"));
    if (errorValue.isString()) {
      const QString message = errorValue.toString().trimmed();
      if (!message.isEmpty()) {
        return message;
      }
    }
    if (errorValue.isObject()) {
      const QJsonObject errorObject = errorValue.toObject();
      const QString message =
          errorObject.value(QStringLiteral("message")).toString().trimmed();
      if (!message.isEmpty()) {
        return message;
      }
      const QJsonObject pathObject =
          errorObject.value(QStringLiteral("path")).toObject();
      const QString tag =
          pathObject.value(QStringLiteral(".tag")).toString().trimmed();
      if (!tag.isEmpty()) {
        return tag;
      }
    }
  }
  return status > 0 ? QStringLiteral("HTTP %1").arg(status)
                    : QStringLiteral("Network request failed.");
}

bool parseJsonObject(const QByteArray &body, QJsonObject *object,
                     QString *error) {
  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(body, &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    if (error) {
      *error = QStringLiteral("Could not parse API response: %1")
                   .arg(parseError.errorString());
    }
    return false;
  }
  if (object) {
    *object = doc.object();
  }
  return true;
}

bool authorizedRequest(
    const RcloneTrash::RemoteTarget &target, const QString &remoteName,
    const QByteArray &method, const QUrl &url, const QByteArray &body,
    HttpResponse *response, QString *error) {
  QString tokenError;
  QString token =
      oauthAccessToken(readRcloneSection(target.rcloneConfig, remoteName),
                       &tokenError);
  if (token.isEmpty()) {
    if (error) {
      *error = tokenError;
    }
    return false;
  }

  QList<QPair<QByteArray, QByteArray>> headers{
      {QByteArrayLiteral("Authorization"),
       QByteArrayLiteral("Bearer ") + token.toUtf8()}};
  if (!body.isEmpty()) {
    headers.append(
        {QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json")});
  }
  *response = httpRequest(method, url, headers, body);
  if (!response->error.isEmpty()) {
    if (error) {
      *error = response->error;
    }
    return false;
  }
  if (response->status == 401) {
    QString refreshError;
    if (!refreshRcloneToken(target, remoteName, &refreshError)) {
      if (error) {
        *error = QStringLiteral("OAuth token rejected and refresh failed: %1")
                     .arg(refreshError);
      }
      return false;
    }
    token =
        oauthAccessToken(readRcloneSection(target.rcloneConfig, remoteName),
                         &tokenError);
    if (token.isEmpty()) {
      if (error) {
        *error = tokenError;
      }
      return false;
    }
    headers[0].second = QByteArrayLiteral("Bearer ") + token.toUtf8();
    *response = httpRequest(method, url, headers, body);
    if (!response->error.isEmpty()) {
      if (error) {
        *error = response->error;
      }
      return false;
    }
  }
  return true;
}

RcloneTrashResult listJottacloud(
    const RcloneTrash::RemoteTarget &target) {
  RcloneTrashResult result;
  QString remoteRoot = target.remoteRoot.trimmed();
  if (remoteRoot.isEmpty()) {
    const QString name = RcloneTrash::remoteName(target);
    if (!name.isEmpty()) {
      remoteRoot = name + QLatin1Char(':');
    }
  }
  if (remoteRoot.isEmpty()) {
    result.error =
        QStringLiteral("The Jottacloud remote has no configured path.");
    return result;
  }

  QStringList args;
  if (!target.rcloneConfig.isEmpty()) {
    args << QStringLiteral("--config") << target.rcloneConfig;
  }
  args << QStringLiteral("lsjson") << QStringLiteral("--recursive")
       << QStringLiteral("--jottacloud-trashed-only") << remoteRoot;
  const ProcessResult process =
      runProcess(RcloneLinks::rcloneBinaryPath(), args, kTrashListTimeoutMs);
  if (!process.started) {
    result.error = QStringLiteral("Could not start rclone: %1")
                       .arg(process.startError);
    return result;
  }
  if (!process.finished || process.exitStatus != QProcess::NormalExit ||
      process.exitCode != 0) {
    result.error = !process.standardError.isEmpty()
                       ? process.standardError
                       : !process.standardOutput.isEmpty()
                             ? process.standardOutput
                             : QStringLiteral(
                                   "rclone could not list Jottacloud trash.");
    return result;
  }

  QJsonParseError parseError;
  const QJsonDocument doc = QJsonDocument::fromJson(
      process.standardOutput.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !doc.isArray()) {
    result.error = QStringLiteral("Could not parse rclone lsjson output: %1")
                       .arg(parseError.errorString());
    return result;
  }

  for (const QJsonValue &value : doc.array()) {
    const QJsonObject object = value.toObject();
    RcloneTrashItem item;
    item.name = object.value(QStringLiteral("Name")).toString();
    item.path = object.value(QStringLiteral("Path")).toString();
    if (item.name.isEmpty()) {
      item.name = item.path.section(QLatin1Char('/'), -1);
    }
    item.directory = object.value(QStringLiteral("IsDir")).toBool();
    item.size = item.directory
                    ? -1
                    : jsonInteger(object.value(QStringLiteral("Size")));
    item.date = object.value(QStringLiteral("ModTime")).toString();
    item.restorable = false;
    item.restoreBlockedReason = QStringLiteral(
        "Jottacloud does not expose a restore operation through rclone; "
        "restore this item from the Jottacloud web client.");
    result.items.append(item);
  }
  result.ok = true;
  return result;
}

RcloneTrashResult listBox(const RcloneTrash::RemoteTarget &target,
                          const QString &remoteName) {
  RcloneTrashResult result;
  if (readRcloneSection(target.rcloneConfig, remoteName).isEmpty()) {
    result.error =
        QStringLiteral("Could not read the rclone config section for %1.")
            .arg(remoteName);
    return result;
  }
  const QString base = configuredEndpoint(
      "OMNITRAY_TRASH_BOX_URL", QStringLiteral("https://api.box.com/2.0"));

  int offset = 0;
  for (int page = 0; page < kMaxPages; ++page) {
    QUrl url(base + QStringLiteral("/folders/trash/items"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("limit"), QStringLiteral("1000"));
    query.addQueryItem(QStringLiteral("offset"), QString::number(offset));
    query.addQueryItem(
        QStringLiteral("fields"),
        QStringLiteral("type,id,name,size,modified_at,trashed_at,parent,"
                       "path_collection,item_status"));
    url.setQuery(query);

    HttpResponse response;
    QString error;
    if (!authorizedRequest(target, remoteName, QByteArrayLiteral("GET"), url,
                           QByteArray(), &response, &error)) {
      result.error = error;
      return result;
    }
    if (response.status != 200) {
      result.error =
          QStringLiteral("Box trash request failed: %1")
              .arg(jsonApiError(response.body, response.status));
      return result;
    }
    QJsonObject object;
    if (!parseJsonObject(response.body, &object, &error)) {
      result.error = error;
      return result;
    }
    const QJsonArray entries =
        object.value(QStringLiteral("entries")).toArray();
    for (const QJsonValue &value : entries) {
      const QJsonObject entry = value.toObject();
      RcloneTrashItem item;
      item.name = entry.value(QStringLiteral("name")).toString();
      item.directory =
          entry.value(QStringLiteral("type")).toString() ==
          QStringLiteral("folder");
      item.size = jsonInteger(entry.value(QStringLiteral("size")));
      item.date = entry.value(QStringLiteral("trashed_at")).toString();
      if (item.date.isEmpty()) {
        item.date = entry.value(QStringLiteral("modified_at")).toString();
      }
      const QString parentName = entry.value(QStringLiteral("parent"))
                                     .toObject()
                                     .value(QStringLiteral("name"))
                                     .toString();
      item.path = parentName;
      item.id = jsonIdString(entry.value(QStringLiteral("id")));
      item.restorable = !item.id.isEmpty();
      if (!item.restorable) {
        item.restoreBlockedReason =
            QStringLiteral("Box did not report an item ID for this entry.");
      }
      result.items.append(item);
    }

    const int count = entries.size();
    if (count == 0) {
      break;
    }
    offset += count;
    const QJsonValue total = object.value(QStringLiteral("total_count"));
    if (total.isDouble()) {
      if (offset >= static_cast<qint64>(total.toDouble())) {
        break;
      }
    } else if (count < 1000) {
      break;
    }
  }
  result.ok = true;
  return result;
}

RcloneTrashResult listDropbox(const RcloneTrash::RemoteTarget &target,
                              const QString &remoteName) {
  RcloneTrashResult result;
  if (readRcloneSection(target.rcloneConfig, remoteName).isEmpty()) {
    result.error =
        QStringLiteral("Could not read the rclone config section for %1.")
            .arg(remoteName);
    return result;
  }
  const QString base = configuredEndpoint(
      "OMNITRAY_TRASH_DROPBOX_URL",
      QStringLiteral("https://api.dropboxapi.com/2"));

  QJsonObject listArg{
      {QStringLiteral("path"), QString()},
      {QStringLiteral("recursive"), true},
      {QStringLiteral("include_deleted"), true},
      {QStringLiteral("include_restorable_info"), true},
      {QStringLiteral("limit"), 2000},
  };
  QUrl listUrl(base + QStringLiteral("/files/list_folder"));
  QByteArray listBody =
      QJsonDocument(listArg).toJson(QJsonDocument::Compact);

  struct DeletedEntry {
    QString name;
    QString pathLower;
    QString pathDisplay;
    bool restorable = true;
  };
  QVector<DeletedEntry> deletedEntries;
  QString cursor;
  bool hasMore = true;
  for (int page = 0; page < kMaxPages && hasMore; ++page) {
    HttpResponse response;
    QString error;
    if (!authorizedRequest(target, remoteName, QByteArrayLiteral("POST"),
                           listUrl, listBody, &response, &error)) {
      result.error = error;
      return result;
    }
    if (response.status != 200) {
      result.error =
          QStringLiteral("Dropbox trash request failed: %1")
              .arg(jsonApiError(response.body, response.status));
      return result;
    }
    QJsonObject object;
    if (!parseJsonObject(response.body, &object, &error)) {
      result.error = error;
      return result;
    }
    for (const QJsonValue &value :
         object.value(QStringLiteral("entries")).toArray()) {
      const QJsonObject entry = value.toObject();
      if (entry.value(QStringLiteral(".tag")).toString() !=
          QStringLiteral("deleted")) {
        continue;
      }
      DeletedEntry deleted;
      deleted.name = entry.value(QStringLiteral("name")).toString();
      deleted.pathLower =
          entry.value(QStringLiteral("path_lower")).toString();
      deleted.pathDisplay =
          entry.value(QStringLiteral("path_display")).toString();
      const QJsonValue isRestorable =
          entry.value(QStringLiteral("is_restorable"));
      if (isRestorable.isBool()) {
        deleted.restorable = isRestorable.toBool();
      }
      deletedEntries.append(deleted);
    }
    hasMore = object.value(QStringLiteral("has_more")).toBool();
    cursor = object.value(QStringLiteral("cursor")).toString();
    if (hasMore && cursor.isEmpty()) {
      hasMore = false;
    }
    if (hasMore) {
      listUrl = QUrl(base + QStringLiteral("/files/list_folder/continue"));
      listBody = QJsonDocument(QJsonObject{{QStringLiteral("cursor"), cursor}})
                     .toJson(QJsonDocument::Compact);
    }
  }

  for (const DeletedEntry &deleted : deletedEntries) {
    RcloneTrashItem item;
    item.name = deleted.name;
    item.path = deleted.pathDisplay.isEmpty() ? deleted.pathLower
                                              : deleted.pathDisplay;
    item.restorePath = deleted.pathLower;
    item.size = -1;
    item.directory = false;
    item.typeKnown = false;
    item.restorable = deleted.restorable && !deleted.pathLower.isEmpty();
    if (!item.restorable) {
      item.restoreBlockedReason = QStringLiteral(
          "Dropbox reports this deleted item can no longer be restored.");
    }
    result.items.append(item);
  }
  for (RcloneTrashItem &item : result.items) {
    if (item.restorePath.isEmpty()) {
      continue;
    }
    const QString childPrefix = item.restorePath + QLatin1Char('/');
    for (const DeletedEntry &other : deletedEntries) {
      if (other.pathLower.startsWith(childPrefix)) {
        item.directory = true;
        item.typeKnown = true;
        item.restorable = false;
        item.restoreBlockedReason = QStringLiteral(
            "Dropbox does not restore deleted folders through its API; "
            "use the Dropbox web client.");
        break;
      }
    }
  }
  result.ok = true;
  return result;
}

bool pcloudSessionAuth(const QString &base,
                       const QMap<QString, QString> &section, QString *auth,
                       QString *error) {
  const QString username = section.value(QStringLiteral("username")).trimmed();
  const QString obscuredPassword =
      section.value(QStringLiteral("password")).trimmed();
  if (username.isEmpty() || obscuredPassword.isEmpty()) {
    if (error) {
      *error = pcloudOAuthMessage();
    }
    return false;
  }

  const ProcessResult reveal = runProcess(
      RcloneLinks::rcloneBinaryPath(),
      {QStringLiteral("reveal"), obscuredPassword}, kAboutTimeoutMs);
  if (!reveal.started) {
    if (error) {
      *error = QStringLiteral("Could not run rclone reveal: %1")
                   .arg(reveal.startError);
    }
    return false;
  }
  if (!reveal.finished || reveal.exitStatus != QProcess::NormalExit ||
      reveal.exitCode != 0 || reveal.standardOutput.isEmpty()) {
    if (error) {
      *error = !reveal.standardError.isEmpty()
                   ? reveal.standardError
                   : QStringLiteral("Could not reveal the pCloud password.");
    }
    return false;
  }
  const QString password = reveal.standardOutput;

  const HttpResponse digestResponse =
      httpRequest(QByteArrayLiteral("GET"), QUrl(base + QStringLiteral("/getdigest")),
                  {});
  if (!digestResponse.error.isEmpty()) {
    if (error) {
      *error = digestResponse.error;
    }
    return false;
  }
  if (digestResponse.status != 200) {
    if (error) {
      *error = QStringLiteral("pCloud getdigest failed: %1")
                   .arg(jsonApiError(digestResponse.body,
                                     digestResponse.status));
    }
    return false;
  }
  QJsonObject digestObject;
  if (!parseJsonObject(digestResponse.body, &digestObject, error)) {
    return false;
  }
  if (digestObject.value(QStringLiteral("result")).toInt(-1) != 0) {
    if (error) {
      *error = QStringLiteral("pCloud getdigest failed: %1")
                   .arg(digestObject.value(QStringLiteral("error"))
                            .toString());
    }
    return false;
  }
  const QString digest =
      digestObject.value(QStringLiteral("digest")).toString();
  if (digest.isEmpty()) {
    if (error) {
      *error = QStringLiteral("pCloud getdigest returned no digest.");
    }
    return false;
  }

  const QString usernameSha1 = QString::fromLatin1(
      QCryptographicHash::hash(username.toLower().toUtf8(),
                               QCryptographicHash::Sha1)
          .toHex());
  const QString passwordDigest = QString::fromLatin1(
      QCryptographicHash::hash(
          (password + usernameSha1 + digest).toUtf8(),
          QCryptographicHash::Sha1)
          .toHex());

  QUrl loginUrl(base + QStringLiteral("/userinfo"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("getauth"), QStringLiteral("1"));
  query.addQueryItem(QStringLiteral("logout"), QStringLiteral("1"));
  query.addQueryItem(QStringLiteral("username"), username);
  query.addQueryItem(QStringLiteral("digest"), digest);
  query.addQueryItem(QStringLiteral("passworddigest"), passwordDigest);
  query.addQueryItem(QStringLiteral("authexpire"), QStringLiteral("31536000"));
  loginUrl.setQuery(query);
  const HttpResponse loginResponse =
      httpRequest(QByteArrayLiteral("GET"), loginUrl, {});
  if (!loginResponse.error.isEmpty()) {
    if (error) {
      *error = loginResponse.error;
    }
    return false;
  }
  if (loginResponse.status != 200) {
    if (error) {
      *error = QStringLiteral("pCloud login failed: %1")
                   .arg(jsonApiError(loginResponse.body, loginResponse.status));
    }
    return false;
  }
  QJsonObject loginObject;
  if (!parseJsonObject(loginResponse.body, &loginObject, error)) {
    return false;
  }
  if (loginObject.value(QStringLiteral("result")).toInt(-1) != 0) {
    if (error) {
      *error = QStringLiteral("pCloud login failed (result %1): %2")
                   .arg(loginObject.value(QStringLiteral("result")).toInt(-1))
                   .arg(loginObject.value(QStringLiteral("error")).toString());
    }
    return false;
  }
  *auth = loginObject.value(QStringLiteral("auth")).toString().trimmed();
  if (auth->isEmpty()) {
    if (error) {
      *error = QStringLiteral("pCloud login returned no auth token.");
    }
    return false;
  }
  return true;
}

qint64 appendPcloudItems(const QJsonArray &contents, const QString &prefix,
                         QVector<RcloneTrashItem> *items) {
  qint64 total = 0;
  for (const QJsonValue &value : contents) {
    const QJsonObject object = value.toObject();
    RcloneTrashItem item;
    item.name = object.value(QStringLiteral("name")).toString();
    item.path = prefix.isEmpty() ? item.name
                                 : prefix + QLatin1Char('/') + item.name;
    item.directory = object.value(QStringLiteral("isfolder")).toBool();
    item.date = object.value(QStringLiteral("modified")).toString();
    if (item.date.isEmpty()) {
      item.date = object.value(QStringLiteral("created")).toString();
    }
    item.id = jsonIdString(object.value(QStringLiteral("id")));
    item.restorable = !item.id.isEmpty();
    if (!item.restorable) {
      item.restoreBlockedReason =
          QStringLiteral("pCloud did not report an item ID for this entry.");
    }
    if (item.directory) {
      const qsizetype index = items->size();
      const qint64 folderSize = appendPcloudItems(
          object.value(QStringLiteral("contents")).toArray(), item.path, items);
      item.size = folderSize;
      items->insert(index, item);
      total += folderSize;
    } else {
      item.size = jsonInteger(object.value(QStringLiteral("size")));
      items->append(item);
      if (item.size > 0) {
        total += item.size;
      }
    }
  }
  return total;
}

RcloneTrashResult listPcloud(const RcloneTrash::RemoteTarget &target,
                             const QString &remoteName) {
  RcloneTrashResult result;
  const QMap<QString, QString> section =
      readRcloneSection(target.rcloneConfig, remoteName);
  if (section.isEmpty()) {
    result.error =
        QStringLiteral("Could not read the rclone config section for %1.")
            .arg(remoteName);
    return result;
  }
  QString hostname = section.value(QStringLiteral("hostname")).trimmed();
  if (hostname.isEmpty()) {
    hostname = QStringLiteral("api.pcloud.com");
  }
  const QString base = configuredEndpoint(
      "OMNITRAY_TRASH_PCLOUD_URL", QStringLiteral("https://") + hostname);

  QString authToken;
  bool oauth = false;
  if (!section.value(QStringLiteral("username")).trimmed().isEmpty() &&
      !section.value(QStringLiteral("password")).trimmed().isEmpty()) {
    QString error;
    if (!pcloudSessionAuth(base, section, &authToken, &error)) {
      result.error = error;
      return result;
    }
  } else {
    QString tokenError;
    authToken = oauthAccessToken(section, &tokenError);
    if (authToken.isEmpty()) {
      result.error = QStringLiteral("%1 (%2)")
                         .arg(pcloudOAuthMessage(), tokenError);
      return result;
    }
    oauth = true;
  }

  QUrl url(base + QStringLiteral("/trash_list"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("folderid"), QStringLiteral("0"));
  query.addQueryItem(QStringLiteral("recursive"), QStringLiteral("1"));
  query.addQueryItem(oauth ? QStringLiteral("access_token")
                           : QStringLiteral("auth"),
                     authToken);
  url.setQuery(query);
  const HttpResponse response =
      httpRequest(QByteArrayLiteral("GET"), url, {});
  if (!response.error.isEmpty()) {
    result.error = response.error;
    return result;
  }
  if (response.status != 200) {
    result.error =
        QStringLiteral("pCloud trash_list failed: %1")
            .arg(jsonApiError(response.body, response.status));
    return result;
  }
  QJsonObject object;
  if (!parseJsonObject(response.body, &object, &result.error)) {
    return result;
  }
  const int apiResult = object.value(QStringLiteral("result")).toInt(-1);
  if (apiResult != 0) {
    const QString message =
        object.value(QStringLiteral("error")).toString().trimmed();
    if (apiResult == 1000 && oauth) {
      result.error = pcloudOAuthMessage();
    } else {
      result.error = QStringLiteral("pCloud trash_list failed (result %1): %2")
                         .arg(apiResult)
                         .arg(message.isEmpty() ? QStringLiteral("unknown error")
                                                : message);
    }
    return result;
  }
  QJsonArray contents =
      object.value(QStringLiteral("metadata"))
          .toObject()
          .value(QStringLiteral("contents"))
          .toArray();
  if (contents.isEmpty() && object.value(QStringLiteral("contents")).isArray()) {
    contents = object.value(QStringLiteral("contents")).toArray();
  }
  appendPcloudItems(contents, QString(), &result.items);
  result.ok = true;
  return result;
}

RcloneTrashResult listOneDrive(const RcloneTrash::RemoteTarget &target,
                               const QString &remoteName) {
  RcloneTrashResult result;
  result.ok = true;
  result.notice = QStringLiteral(
      "OneDrive Personal does not expose recycle bin item listing via rclone "
      "or Microsoft Graph.");
  QStringList args;
  if (!target.rcloneConfig.isEmpty()) {
    args << QStringLiteral("--config") << target.rcloneConfig;
  }
  args << QStringLiteral("about") << QStringLiteral("--json")
       << QStringLiteral("--full") << remoteName + QLatin1Char(':');
  const ProcessResult process =
      runProcess(RcloneLinks::rcloneBinaryPath(), args, kAboutTimeoutMs);
  if (process.started && process.finished &&
      process.exitStatus == QProcess::NormalExit && process.exitCode == 0) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(
        process.standardOutput.toUtf8(), &parseError);
    if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
      const QJsonValue trashed =
          doc.object().value(QStringLiteral("trashed"));
      if (trashed.isDouble()) {
        result.notice +=
            QStringLiteral(" Total trashed size reported by rclone: %1.")
                .arg(RcloneTrash::formatSize(jsonInteger(trashed)));
      }
    }
  }
  return result;
}

bool restoreBoxItem(const RcloneTrash::RemoteTarget &target,
                    const QString &remoteName, const RcloneTrashItem &item,
                    QString *error) {
  if (item.id.trimmed().isEmpty()) {
    if (error) {
      *error = QStringLiteral("Box did not report an item ID for %1.")
                   .arg(item.name);
    }
    return false;
  }
  const QString base = configuredEndpoint(
      "OMNITRAY_TRASH_BOX_URL", QStringLiteral("https://api.box.com/2.0"));
  const QString kind = item.directory ? QStringLiteral("folders")
                                      : QStringLiteral("files");
  const QUrl url(base + QLatin1Char('/') + kind + QLatin1Char('/') +
                 QString::fromLatin1(
                     QUrl::toPercentEncoding(item.id.trimmed())));
  HttpResponse response;
  QString requestError;
  if (!authorizedRequest(target, remoteName, QByteArrayLiteral("POST"), url,
                         QByteArrayLiteral("{}"), &response, &requestError)) {
    if (error) {
      *error = requestError;
    }
    return false;
  }
  if (response.status < 200 || response.status >= 300) {
    if (error) {
      *error = QStringLiteral("Box restore failed for %1: %2")
                   .arg(item.name,
                        jsonApiError(response.body, response.status));
    }
    return false;
  }
  return true;
}

bool restoreDropboxItem(const RcloneTrash::RemoteTarget &target,
                        const QString &remoteName, const RcloneTrashItem &item,
                        QString *error) {
  if (item.directory && item.typeKnown) {
    if (error) {
      *error = QStringLiteral(
          "Dropbox does not restore deleted folders through its API; use the "
          "Dropbox web client for %1.")
                   .arg(item.name);
    }
    return false;
  }
  const QString path = item.restorePath.trimmed().isEmpty()
                           ? item.path.trimmed()
                           : item.restorePath.trimmed();
  if (path.isEmpty()) {
    if (error) {
      *error = QStringLiteral("Dropbox did not report a path for %1.")
                   .arg(item.name);
    }
    return false;
  }
  const QString base = configuredEndpoint(
      "OMNITRAY_TRASH_DROPBOX_URL",
      QStringLiteral("https://api.dropboxapi.com/2"));

  const QUrl revisionsUrl(base + QStringLiteral("/files/list_revisions"));
  const QJsonObject revisionArg{
      {QStringLiteral("path"), path},
      {QStringLiteral("mode"), QStringLiteral("path")},
      {QStringLiteral("limit"), 1},
      {QStringLiteral("include_restorable_info"), true},
  };
  HttpResponse revisionResponse;
  QString requestError;
  if (!authorizedRequest(
          target, remoteName, QByteArrayLiteral("POST"), revisionsUrl,
          QJsonDocument(revisionArg).toJson(QJsonDocument::Compact),
          &revisionResponse, &requestError)) {
    if (error) {
      *error = requestError;
    }
    return false;
  }
  if (revisionResponse.status != 200) {
    if (error) {
      *error =
          revisionResponse.body.contains("not_file")
              ? QStringLiteral(
                    "Dropbox does not restore deleted folders through its API; "
                    "use the Dropbox web client for %1.")
                    .arg(item.name)
              : QStringLiteral("Dropbox could not look up a revision for %1: %2")
                    .arg(item.name,
                         jsonApiError(revisionResponse.body,
                                      revisionResponse.status));
    }
    return false;
  }
  QJsonObject revisionObject;
  if (!parseJsonObject(revisionResponse.body, &revisionObject, error)) {
    return false;
  }
  const QJsonArray revisions =
      revisionObject.value(QStringLiteral("entries")).toArray();
  if (revisions.isEmpty()) {
    if (error) {
      *error =
          QStringLiteral("Dropbox reported no restorable revision for %1.")
              .arg(item.name);
    }
    return false;
  }
  const QJsonObject firstRevision = revisions.first().toObject();
  const QJsonValue restorableValue =
      firstRevision.value(QStringLiteral("is_restorable"));
  if (restorableValue.isBool() && !restorableValue.toBool()) {
    if (error) {
      *error = QStringLiteral("Dropbox reports %1 can no longer be restored.")
                   .arg(item.name);
    }
    return false;
  }
  const QString rev =
      firstRevision.value(QStringLiteral("rev")).toString().trimmed();
  if (rev.isEmpty()) {
    if (error) {
      *error = QStringLiteral("Dropbox returned no revision for %1.")
                   .arg(item.name);
    }
    return false;
  }

  const QUrl restoreUrl(base + QStringLiteral("/files/restore"));
  const QJsonObject restoreArg{
      {QStringLiteral("path"), path},
      {QStringLiteral("rev"), rev},
  };
  HttpResponse restoreResponse;
  if (!authorizedRequest(
          target, remoteName, QByteArrayLiteral("POST"), restoreUrl,
          QJsonDocument(restoreArg).toJson(QJsonDocument::Compact),
          &restoreResponse, &requestError)) {
    if (error) {
      *error = requestError;
    }
    return false;
  }
  if (restoreResponse.status != 200) {
    if (error) {
      *error = QStringLiteral("Dropbox restore failed for %1: %2")
                   .arg(item.name,
                        jsonApiError(restoreResponse.body,
                                     restoreResponse.status));
    }
    return false;
  }
  return true;
}

} // namespace

namespace RcloneTrash {

RemoteTarget targetForRoot(const SyncRoot &root) {
  RemoteTarget target;
  target.remote = root.remote.trimmed();
  target.remoteRoot = root.remoteRoot.trimmed();
  target.backend = root.backend.trimmed();
  target.rcloneConfig = root.rcloneConfig.trimmed();
  target.webUrl = root.webUrl.trimmed();
  if (target.remote.isEmpty()) {
    const qsizetype colon = target.remoteRoot.indexOf(QLatin1Char(':'));
    if (colon > 0) {
      target.remote = target.remoteRoot.left(colon).trimmed();
    }
  }
  return target;
}

QString remoteName(const RemoteTarget &target) {
  if (!target.remote.trimmed().isEmpty()) {
    return target.remote.trimmed();
  }
  const QString root = target.remoteRoot.trimmed();
  const qsizetype colon = root.indexOf(QLatin1Char(':'));
  if (colon > 0) {
    return root.left(colon).trimmed();
  }
  return {};
}

RcloneTrashResult list(const RemoteTarget &target) {
  const QString name = remoteName(target);
  QString backend = target.backend.trimmed().toLower();
  if (backend.isEmpty() && !target.rcloneConfig.isEmpty() && !name.isEmpty()) {
    backend = readRcloneSection(target.rcloneConfig, name)
                  .value(QStringLiteral("type"))
                  .trimmed()
                  .toLower();
  }

  if (backend == QStringLiteral("jottacloud")) {
    return listJottacloud(target);
  }
  if (backend == QStringLiteral("box")) {
    return listBox(target, name);
  }
  if (backend == QStringLiteral("dropbox")) {
    return listDropbox(target, name);
  }
  if (backend == QStringLiteral("pcloud")) {
    return listPcloud(target, name);
  }
  if (backend == QStringLiteral("onedrive")) {
    return listOneDrive(target, name);
  }
  if (backend == QStringLiteral("mega")) {
    RcloneTrashResult result;
    result.ok = true;
    result.notice = QStringLiteral(
        "MEGA does not expose its Rubbish Bin through rclone. Use Open web "
        "client to view, restore, or empty trash.");
    return result;
  }

  RcloneTrashResult result;
  result.ok = true;
  result.notice =
      backend.isEmpty()
          ? QStringLiteral("This remote has no rclone backend type configured.")
          : QStringLiteral("Trash listing is not supported for backend '%1'.")
                .arg(backend);
  return result;
}

RcloneTrashRestoreResult restore(const RemoteTarget &target,
                                 const QVector<RcloneTrashItem> &items) {
  RcloneTrashRestoreResult result;
  if (items.isEmpty()) {
    result.ok = true;
    return result;
  }
  const QString name = remoteName(target);
  QString backend = target.backend.trimmed().toLower();
  if (backend.isEmpty() && !target.rcloneConfig.isEmpty() && !name.isEmpty()) {
    backend = readRcloneSection(target.rcloneConfig, name)
                  .value(QStringLiteral("type"))
                  .trimmed()
                  .toLower();
  }

  if (backend == QStringLiteral("box")) {
    for (const RcloneTrashItem &item : items) {
      if (!item.restorable) {
        result.errors.append(
            item.restoreBlockedReason.isEmpty()
                ? QStringLiteral("Box restore is not available for %1.")
                      .arg(item.name)
                : item.restoreBlockedReason);
        continue;
      }
      QString error;
      if (restoreBoxItem(target, name, item, &error)) {
        ++result.restored;
      } else {
        result.errors.append(error);
      }
    }
    result.ok = result.errors.isEmpty() && result.restored == items.size();
    return result;
  }
  if (backend == QStringLiteral("dropbox")) {
    for (const RcloneTrashItem &item : items) {
      if (!item.restorable && !item.restoreBlockedReason.isEmpty()) {
        result.errors.append(item.restoreBlockedReason);
        continue;
      }
      QString error;
      if (restoreDropboxItem(target, name, item, &error)) {
        ++result.restored;
      } else {
        result.errors.append(error);
      }
    }
    result.ok = result.errors.isEmpty() && result.restored == items.size();
    return result;
  }
  if (backend == QStringLiteral("pcloud")) {
    const QMap<QString, QString> section =
        readRcloneSection(target.rcloneConfig, name);
    if (section.isEmpty()) {
      result.errors.append(
          QStringLiteral("Could not read the rclone config section for %1.")
              .arg(name));
      return result;
    }
    QString hostname = section.value(QStringLiteral("hostname")).trimmed();
    if (hostname.isEmpty()) {
      hostname = QStringLiteral("api.pcloud.com");
    }
    const QString base = configuredEndpoint(
        "OMNITRAY_TRASH_PCLOUD_URL", QStringLiteral("https://") + hostname);
    QString authToken;
    QString authError;
    if (!pcloudSessionAuth(base, section, &authToken, &authError)) {
      result.errors.append(authError);
      return result;
    }
    for (const RcloneTrashItem &item : items) {
      if (item.id.trimmed().isEmpty()) {
        result.errors.append(
            QStringLiteral("pCloud did not report an item ID for %1.")
                .arg(item.name));
        continue;
      }
      QUrl url(base + QStringLiteral("/trash_restorepath"));
      QUrlQuery query;
      query.addQueryItem(item.directory ? QStringLiteral("folderid")
                                        : QStringLiteral("fileid"),
                         item.id.trimmed());
      query.addQueryItem(QStringLiteral("auth"), authToken);
      url.setQuery(query);
      const HttpResponse response =
          httpRequest(QByteArrayLiteral("GET"), url, {});
      if (!response.error.isEmpty()) {
        result.errors.append(response.error);
        continue;
      }
      if (response.status != 200) {
        result.errors.append(
            QStringLiteral("pCloud restore failed for %1: %2")
                .arg(item.name,
                     jsonApiError(response.body, response.status)));
        continue;
      }
      QJsonObject object;
      QString parseError;
      if (!parseJsonObject(response.body, &object, &parseError)) {
        result.errors.append(parseError);
        continue;
      }
      const int apiResult = object.value(QStringLiteral("result")).toInt(-1);
      if (apiResult != 0) {
        const QString message =
            object.value(QStringLiteral("error")).toString().trimmed();
        result.errors.append(
            QStringLiteral("pCloud restore failed for %1 (result %2): %3")
                .arg(item.name)
                .arg(apiResult)
                .arg(message.isEmpty() ? QStringLiteral("unknown error")
                                       : message));
        continue;
      }
      ++result.restored;
    }
    result.ok = result.errors.isEmpty() && result.restored == items.size();
    return result;
  }

  QString unsupported;
  if (backend == QStringLiteral("jottacloud")) {
    unsupported = QStringLiteral(
        "Jottacloud does not expose a restore operation through rclone; "
        "restore items from the Jottacloud web client.");
  } else if (backend == QStringLiteral("mega")) {
    unsupported = QStringLiteral(
        "MEGA does not expose its Rubbish Bin through rclone; restore items "
        "from the MEGA web client.");
  } else if (backend == QStringLiteral("onedrive")) {
    unsupported = QStringLiteral(
        "OneDrive Personal does not expose recycle bin item restore via "
        "rclone or Microsoft Graph.");
  } else {
    unsupported =
        backend.isEmpty()
            ? QStringLiteral("This remote has no rclone backend type configured.")
            : QStringLiteral("Trash restore is not supported for backend '%1'.")
                  .arg(backend);
  }
  for (const RcloneTrashItem &item : items) {
    result.errors.append(item.restoreBlockedReason.isEmpty()
                             ? unsupported
                             : item.restoreBlockedReason);
  }
  return result;
}

QString formatSize(qint64 bytes) {
  if (bytes < 0) {
    return QStringLiteral("—");
  }
  const char *units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB"};
  double value = static_cast<double>(bytes);
  int unit = 0;
  while (value >= 1024.0 && unit < 5) {
    value /= 1024.0;
    ++unit;
  }
  if (unit == 0) {
    return QStringLiteral("%1 B").arg(bytes);
  }
  return QStringLiteral("%1 %2")
      .arg(QString::number(value, 'f', 1), QLatin1String(units[unit]));
}

} // namespace RcloneTrash
