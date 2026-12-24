#include "streaming/core/torrentstreamclient.h"
#include <common-qt/prelude.h>

#include <common-qt/file_classification.h>
#include <common-qt/media_filename_parser.h>
#include <common-qt/pending_network_tracker.h>

#include <QHttpMultiPart>
#include <QNetworkAccessManager>
#include <QNetworkReply>


namespace {

QByteArray base32Decode(const QString &text) {
  static const QString alphabet = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567");
  quint64 buffer = 0;
  int bits = 0;
  QByteArray decoded;
  for (const QChar character : text.toUpper()) {
    const int value = alphabet.indexOf(character);
    if (value < 0) {
      return {};
    }
    buffer = (buffer << 5) | static_cast<quint64>(value);
    bits += 5;
    if (bits >= 8) {
      bits -= 8;
      decoded.append(static_cast<char>((buffer >> bits) & 0xFF));
    }
  }
  return decoded;
}

void readJsonReply(TorrentStreamClient *client, QNetworkReply *reply,
                   const std::function<void(bool, const QJsonDocument &, const QString &)> &done) {
  const QByteArray body = reply->readAll();
  const QVariant statusAttribute = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
  const int status = statusAttribute.isValid() ? statusAttribute.toInt() : 0;
  const bool transportFailed = reply->error() != QNetworkReply::NoError && status == 0;

  QJsonParseError parseError{};
  const QJsonDocument document = QJsonDocument::fromJson(body, &parseError);

  QString error;
  if (reply->error() != QNetworkReply::NoError) {
    error = document.object().value(QStringLiteral("error")).toString();
    if (error.isEmpty()) {
      error = reply->errorString();
    }
  } else if (status < 200 || status >= 300) {
    error = document.object().value(QStringLiteral("error")).toString();
    if (error.isEmpty()) {
      error = QStringLiteral("HTTP %1").arg(status);
    }
  } else if (!body.trimmed().isEmpty() && parseError.error != QJsonParseError::NoError) {
    error = QStringLiteral("Invalid JSON from watchlistd: %1").arg(parseError.errorString());
  }

  if (transportFailed) {
    emit client->transportFailed();
  }
  done(error.isEmpty(), document, error);
  reply->deleteLater();
}

} // namespace

TorrentStreamClient::TorrentStreamClient(QObject *parent)
    : QObject(parent), m_nam(new QNetworkAccessManager(this)) {
  CommonUi::PendingNetworkTracker::instance().registerManager(m_nam);
}

void TorrentStreamClient::setBaseUrl(const QUrl &baseUrl) {
  m_baseUrl = baseUrl;
}

QUrl TorrentStreamClient::apiUrl(const QString &relativePath) const {
  QUrl url = m_baseUrl;
  QString path = url.path();
  while (path.endsWith(QLatin1Char('/'))) {
    path.chop(1);
  }
  path += QLatin1Char('/');
  path += relativePath.startsWith(QLatin1Char('/')) ? relativePath.mid(1) : relativePath;
  url.setPath(path);
  return url;
}

QNetworkRequest TorrentStreamClient::request(const QString &relativePath) const {
  QNetworkRequest networkRequest(apiUrl(relativePath));
  networkRequest.setHeader(QNetworkRequest::ContentTypeHeader,
                           QStringLiteral("application/json"));
  networkRequest.setTransferTimeout(30000);
  return networkRequest;
}

void TorrentStreamClient::postJson(const QString &relativePath, const QJsonObject &payload,
                                   ObjectCallback done) {
  QNetworkReply *reply =
      m_nam->post(request(relativePath), QJsonDocument(payload).toJson(QJsonDocument::Compact));
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &document, const QString &error) {
                    done(ok, document.object(), error);
                  });
  });
}

void TorrentStreamClient::ping(ResultCallback done) {
  QNetworkRequest networkRequest(apiUrl(QStringLiteral("ping")));
  // A dead daemon must fail fast; the manager polls this before every stream.
  networkRequest.setTransferTimeout(2500);
  QNetworkReply *reply = m_nam->get(networkRequest);
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool ok = reply->error() == QNetworkReply::NoError && status == 200;
    const bool transportError = reply->error() != QNetworkReply::NoError && status == 0;
    const QString error = ok ? QString() : reply->errorString();
    reply->deleteLater();
    if (transportError) {
      emit transportFailed();
    }
    done(ok, error);
  });
}

void TorrentStreamClient::addTorrent(const QString &link, const QString &title,
                                     ObjectCallback done) {
  postJson(QStringLiteral("torrents"),
           {{QStringLiteral("source"), link}, {QStringLiteral("title"), title}}, std::move(done));
}

void TorrentStreamClient::addTorrentFile(const QString &filePath, const QString &title,
                                         ObjectCallback done) {
  const QFileInfo info(filePath);
  if (!info.isFile()) {
    done(false, {}, QStringLiteral("Torrent file not found: %1").arg(filePath));
    return;
  }

  QNetworkRequest networkRequest(apiUrl(QStringLiteral("torrents")));
  networkRequest.setTransferTimeout(60000);

  auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
  auto *file = new QFile(info.absoluteFilePath());
  if (!file->open(QIODevice::ReadOnly)) {
    const QString error = file->errorString();
    delete file;
    delete multiPart;
    done(false, {}, QStringLiteral("Cannot read %1: %2").arg(filePath, error));
    return;
  }

  QString safeName = info.fileName();
  safeName.replace(QLatin1Char('"'), QLatin1Char('_'));
  QHttpPart filePart;
  filePart.setHeader(QNetworkRequest::ContentTypeHeader,
                     QStringLiteral("application/x-bittorrent"));
  filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                     QStringLiteral("form-data; name=\"file\"; filename=\"%1\"").arg(safeName));
  filePart.setBodyDevice(file);
  file->setParent(multiPart);
  multiPart->append(filePart);

  if (!title.trimmed().isEmpty()) {
    QHttpPart titlePart;
    titlePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"title\""));
    titlePart.setBody(title.trimmed().toUtf8());
    multiPart->append(titlePart);
  }

  QNetworkReply *reply = m_nam->post(networkRequest, multiPart);
  multiPart->setParent(reply);
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &document, const QString &error) {
                    done(ok, document.object(), error);
                  });
  });
}

void TorrentStreamClient::getTorrent(const QString &hash, ObjectCallback done) {
  QNetworkReply *reply = m_nam->get(request(QStringLiteral("torrents/") + hash));
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &document, const QString &error) {
                    done(ok, document.object(), error);
                  });
  });
}

void TorrentStreamClient::dropTorrent(const QString &hash, ResultCallback done) {
  QNetworkReply *reply = m_nam->deleteResource(request(QStringLiteral("torrents/") + hash));
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &, const QString &error) {
                    done(ok, error);
                  });
  });
}

void TorrentStreamClient::listTorrents(ArrayCallback done) {
  QNetworkReply *reply = m_nam->get(request(QStringLiteral("torrents")));
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &document, const QString &error) {
                    if (!ok) {
                      done(false, {}, error);
                      return;
                    }
                    done(true, document.object().value(QStringLiteral("torrents")).toArray(),
                         QString());
                  });
  });
}

void TorrentStreamClient::searchTorrents(const QString &query, SearchCallback done) {
  const QString trimmed = query.trimmed();
  if (trimmed.isEmpty()) {
    done(false, {}, {}, QStringLiteral("Type what to search for."));
    return;
  }

  QUrl url = apiUrl(QStringLiteral("torrents/search"));
  QUrlQuery params;
  params.addQueryItem(QStringLiteral("q"), trimmed);
  url.setQuery(params);

  QNetworkRequest networkRequest(url);
  // Jackett fans out to every indexer, so allow more than the write timeout.
  networkRequest.setTransferTimeout(45000);
  QNetworkReply *reply = m_nam->get(networkRequest);
  connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
    readJsonReply(this, reply,
                  [done](bool ok, const QJsonDocument &document, const QString &error) {
                    if (!ok) {
                      done(false, {}, {}, error);
                      return;
                    }
                    QStringList warnings;
                    const QList<TorrentSearchResult> results =
                        parseSearchResults(document.object(), &warnings);
                    done(true, results, warnings, QString());
                  });
  });
}

QList<TorrentSearchResult> TorrentStreamClient::parseSearchResults(const QJsonObject &payload,
                                                                   QStringList *warnings) {
  QList<TorrentSearchResult> results;
  const QJsonArray array = payload.value(QStringLiteral("results")).toArray();
  results.reserve(array.size());
  for (const QJsonValue &value : array) {
    const QJsonObject object = value.toObject();
    TorrentSearchResult result;
    result.name = object.value(QStringLiteral("name")).toString().trimmed();
    result.source = object.value(QStringLiteral("source")).toString().trimmed();
    if (result.name.isEmpty() || result.source.isEmpty()) {
      continue;
    }
    result.sizeBytes = object.value(QStringLiteral("size_bytes")).toInteger();
    result.seeders = object.value(QStringLiteral("seeders")).toInt(-1);
    result.leechers = object.value(QStringLiteral("leechers")).toInt(-1);
    result.engine = object.value(QStringLiteral("engine")).toString();
    result.pageUrl = object.value(QStringLiteral("page_url")).toString();
    results.append(result);
  }
  if (warnings) {
    const QJsonArray warningsArray = payload.value(QStringLiteral("warnings")).toArray();
    for (const QJsonValue &value : warningsArray) {
      const QString warning = value.toString().trimmed();
      if (!warning.isEmpty()) {
        warnings->append(warning);
      }
    }
  }
  return results;
}

QUrl TorrentStreamClient::streamUrl(const QString &hash, int fileId,
                                    const QString &fileName) const {
  return streamUrlFor(m_baseUrl, hash, fileId, fileName);
}

QUrl TorrentStreamClient::streamUrlFor(const QUrl &baseUrl, const QString &hash, int fileId,
                                       const QString &fileName) {
  QUrl url = baseUrl;
  QString base = url.path();
  while (base.endsWith(QLatin1Char('/'))) {
    base.chop(1);
  }
  QString name = QFileInfo(QDir::fromNativeSeparators(fileName)).fileName();
  if (name.isEmpty()) {
    name = QStringLiteral("stream");
  }
  url.setPath(base + QStringLiteral("/torrents/") + hash + QStringLiteral("/stream/") +
              QString::number(fileId) + QLatin1Char('/') + name);
  return url;
}

QString TorrentStreamClient::infoHash(const QString &magnetOrHash) {
  const QString text = magnetOrHash.trimmed();
  if (text.isEmpty()) {
    return {};
  }

  static const QRegularExpression btih(
      QStringLiteral(R"(urn:btih:([A-Za-z0-9]+))"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match = btih.match(text);
  QString value = match.hasMatch() ? match.captured(1) : text;

  if (value.size() == 40) {
    static const QRegularExpression hex(QStringLiteral("^[0-9A-Fa-f]{40}$"));
    if (hex.match(value).hasMatch()) {
      return value.toLower();
    }
  }
  if (value.size() == 32) {
    const QByteArray decoded = base32Decode(value);
    if (decoded.size() == 20) {
      return QString::fromLatin1(decoded.toHex());
    }
  }
  return {};
}

QList<TorrentFileInfo> TorrentStreamClient::parseFileStats(const QJsonObject &status) {
  QList<TorrentFileInfo> files;
  const QJsonArray stats = status.value(QStringLiteral("file_stats")).toArray();
  files.reserve(stats.size());
  for (const QJsonValue &value : stats) {
    const QJsonObject object = value.toObject();
    TorrentFileInfo file;
    file.id = object.value(QStringLiteral("id")).toInt();
    file.path = object.value(QStringLiteral("path")).toString();
    file.length = object.value(QStringLiteral("length")).toInteger();
    if (file.id > 0 && !file.path.isEmpty()) {
      files.append(file);
    }
  }
  return files;
}

int TorrentStreamClient::chooseFile(const QList<TorrentFileInfo> &files,
                                    const QString &episodeHint) {
  if (files.isEmpty()) {
    return -1;
  }

  QList<TorrentFileInfo> candidates;
  for (const TorrentFileInfo &file : files) {
    if (isVideoFile(file.path)) {
      candidates.append(file);
    }
  }
  if (candidates.isEmpty()) {
    candidates = files;
  }

  QList<TorrentFileInfo> withoutSamples;
  for (const TorrentFileInfo &file : candidates) {
    if (!file.path.contains(QStringLiteral("sample"), Qt::CaseInsensitive)) {
      withoutSamples.append(file);
    }
  }
  if (!withoutSamples.isEmpty()) {
    candidates = withoutSamples;
  }

  const CommonUi::SeasonEpisode wanted =
      CommonUi::MediaFilenameParser::parseSeasonEpisode(episodeHint);
  if (wanted.isValid()) {
    QList<TorrentFileInfo> matches;
    for (const TorrentFileInfo &file : candidates) {
      const CommonUi::SeasonEpisode candidate =
          CommonUi::MediaFilenameParser::parseSeasonEpisode(file.path);
      if (candidate.isValid() && candidate.season == wanted.season &&
          candidate.episode == wanted.episode) {
        matches.append(file);
      }
    }
    if (!matches.isEmpty()) {
      candidates = matches;
    }
  }

  std::sort(candidates.begin(), candidates.end(),
            [](const TorrentFileInfo &left, const TorrentFileInfo &right) {
              return left.length > right.length;
            });
  return candidates.first().id;
}

bool TorrentStreamClient::isVideoFile(const QString &path) {
  return CommonUi::FileClassification::isVideoExtension(QFileInfo(path).suffix());
}
