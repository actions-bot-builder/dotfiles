#include "media/playback/remoteplayback.h"

#include <common-qt/media_filename_parser.h>

#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QXmlStreamReader>

namespace {

QString cleanPath(QString path) {
  path = QDir::fromNativeSeparators(path.trimmed());
  while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) {
    path.chop(1);
  }
  return path;
}

/// Per segment, so `/` survives escaping and names with spaces still resolve.
QString encodeSegments(const QString &path) {
  QStringList encoded;
  for (const QString &segment : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
    encoded.append(QString::fromUtf8(QUrl::toPercentEncoding(segment)));
  }
  return encoded.join(QLatin1Char('/'));
}

} // namespace

QString RemotePlayback::streamBaseUrl(const RemoteMediaSource &source) {
  if (!source.isValid()) {
    return {};
  }
  return QStringLiteral("http://%1:%2/media/%3/")
      .arg(source.address.trimmed())
      .arg(source.port)
      .arg(QString::fromUtf8(QUrl::toPercentEncoding(source.itemId.trimmed())));
}

QString RemotePlayback::relativePath(const QString &recordedPath, const QString &peerFolder) {
  const QString recorded = cleanPath(recordedPath);
  const QString folder = cleanPath(peerFolder);
  if (recorded.isEmpty() || folder.isEmpty()) {
    return {};
  }
  // A book's copy is a single file.
  if (recorded == folder) {
    return QFileInfo(recorded).fileName();
  }
  if (!recorded.startsWith(folder + QLatin1Char('/'))) {
    return {};
  }
  return recorded.mid(folder.size() + 1);
}

QString RemotePlayback::fileUrl(const QString &baseUrl, const QString &relativePath) {
  const QString base = baseUrl.trimmed();
  const QString encoded = encodeSegments(cleanPath(relativePath));
  if (base.isEmpty() || encoded.isEmpty()) {
    return {};
  }
  return base + encoded;
}

QString RemotePlayback::fileUrl(const RemoteMediaSource &source, const QString &relativePath) {
  return fileUrl(streamBaseUrl(source), relativePath);
}

QString RemotePlayback::folderUrl(const RemoteMediaSource &source, const QString &relativeFolder) {
  const QString base = streamBaseUrl(source);
  if (base.isEmpty()) {
    return {};
  }
  const QString encoded = encodeSegments(cleanPath(relativeFolder));
  return encoded.isEmpty() ? base : base + encoded + QLatin1Char('/');
}

QString RemotePlayback::peerPath(const RemoteMediaSource &source, const QString &relativePath) {
  const QString relative = cleanPath(relativePath);
  const QString folder = cleanPath(source.folder);
  if (relative.isEmpty() || folder.isEmpty()) {
    return {};
  }
  return folder + QLatin1Char('/') + relative;
}

QStringList RemotePlayback::namesFromDavMultistatus(const QByteArray &xml) {
  QStringList names;
  QXmlStreamReader reader(xml);
  while (!reader.atEnd()) {
    if (reader.readNext() != QXmlStreamReader::StartElement) {
      continue;
    }
    if (reader.name() != QStringLiteral("displayname")) {
      continue;
    }
    const QString name = reader.readElementText().trimmed();
    if (!name.isEmpty()) {
      names.append(name);
    }
  }
  return names;
}

bool RemotePlayback::episodeFinished(double positionSeconds, double durationSeconds,
                                     const QList<MediaChapter> &chapters) {
  PlaybackPosition position;
  position.found = positionSeconds > 0.0;
  position.timeSeconds = positionSeconds;
  position.lengthSeconds = durationSeconds;
  return PlaybackResolver::isInsideCreditsChapter(chapters, positionSeconds) ||
         PlaybackResolver::isInsideShortFinalChapter(chapters, positionSeconds) ||
         PlaybackResolver::isNearEndOfFile(position);
}

QString RemotePlayback::listedName(const QString &currentName, const QStringList &names) {
  const QString current = QFileInfo(currentName).fileName();
  for (const QString &name : names) {
    if (name.compare(current, Qt::CaseInsensitive) == 0) {
      return name;
    }
  }
  const SeasonEpisodeNumber wanted = PlaybackResolver::seasonEpisodeFromPath(current);
  if (!wanted.isValid()) {
    return {};
  }
  QString nearest;
  int nearestEpisode = 0;
  for (const QString &name : names) {
    // Sidecars share the episode code, and the listing also names folders.
    if (!CommonUi::MediaFilenameParser::isMediaFile(name)) {
      continue;
    }
    const SeasonEpisodeNumber candidate = PlaybackResolver::seasonEpisodeFromPath(name);
    if (!candidate.isValid() || candidate.season != wanted.season ||
        candidate.episode < wanted.episode) {
      continue;
    }
    if (nearest.isEmpty() || candidate.episode < nearestEpisode) {
      nearest = name;
      nearestEpisode = candidate.episode;
    }
  }
  return nearest;
}

QString RemotePlayback::nextEpisodeName(const QString &currentName, const QStringList &names) {
  return CommonUi::MediaFilenameParser::findNextEpisodeFile(currentName, names);
}
