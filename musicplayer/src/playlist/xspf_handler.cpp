#include "xspf_handler.h"

#include <common-qt/prelude.h>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <limits>

namespace {

constexpr auto kRevisionRel = "urn:dotfiles:musicplayer:data-revision";

/// A corrupt marker must not read as "old enough to overwrite".
constexpr int kUnreadableRevision = std::numeric_limits<int>::max();

} // namespace

QString XspfHandler::dataRevisionRel() {
  return QString::fromLatin1(kRevisionRel);
}

std::optional<XspfHandler::Document> XspfHandler::readDocument(const QString &filePath) {
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }

  Document document;
  QXmlStreamReader xml(&file);

  if (!xml.readNextStartElement() || xml.name() != QLatin1String("playlist")) {
    return std::nullopt;
  }

  TrackItem current;
  bool inTrack = false;
  const QUrl playlistBase = QUrl::fromLocalFile(QFileInfo(filePath).absoluteFilePath());

  while (!xml.atEnd() && !xml.hasError()) {
    const auto token = xml.readNext();
    if (token == QXmlStreamReader::StartElement) {
      const QStringView name = xml.name();
      if (name == QLatin1String("track")) {
        inTrack = true;
        current = TrackItem{};
      } else if (inTrack) {
        if (name == QLatin1String("location")) {
          const QString rawLoc = xml.readElementText().trimmed();
          if (rawLoc.isEmpty()) {
            continue;
          }
          QUrl location(rawLoc);
          if (location.isRelative()) {
            location = playlistBase.resolved(location);
          }
          const QString path = location.isLocalFile() ? location.toLocalFile() : rawLoc;
          current.filePath = path;
          const QFileInfo fi(path);
          current.canonicalPath = fi.canonicalFilePath();
          if (current.canonicalPath.isEmpty()) {
            current.canonicalPath = QDir::cleanPath(path);
          }
          if (fi.exists()) {
            current.lastModifiedTime = fi.lastModified().toMSecsSinceEpoch();
          }
        } else if (name == QLatin1String("title")) {
          current.title = xml.readElementText();
        } else if (name == QLatin1String("creator")) {
          current.artist = xml.readElementText();
        } else if (name == QLatin1String("album")) {
          current.album = xml.readElementText();
        } else if (name == QLatin1String("duration")) {
          current.durationMs = xml.readElementText().toLongLong();
        }
      } else if (name == QLatin1String("meta") &&
                 xml.attributes().value(QLatin1String("rel")) == QLatin1String(kRevisionRel)) {
        // Playlist-level meta only: a track's own meta belongs to the track.
        bool ok = false;
        const int revision = xml.readElementText().trimmed().toInt(&ok);
        document.dataRevision = (ok && revision >= 0) ? revision : kUnreadableRevision;
      }
    } else if (token == QXmlStreamReader::EndElement) {
      if (xml.name() == QLatin1String("track")) {
        inTrack = false;
        if (!current.filePath.isEmpty()) {
          document.tracks.append(current);
        }
      }
    }
  }

  // A truncated document must not pass as a valid partial playlist.
  if (xml.hasError() || inTrack) {
    return {};
  }

  return document;
}

int XspfHandler::declaredDataRevision(const QString &filePath) {
  const auto document = readDocument(filePath);
  return document ? document->dataRevision : 0;
}

std::optional<QList<TrackItem>> XspfHandler::readPlaylist(const QString &filePath) {
  auto document = readDocument(filePath);
  if (!document) {
    return std::nullopt;
  }
  return std::move(document->tracks);
}

QByteArray XspfHandler::buildPlaylist(const QString &title, const QList<TrackItem> &tracks) {
  QByteArray bytes;
  QXmlStreamWriter xml(&bytes);
  xml.setAutoFormatting(true);
  xml.writeStartDocument();
  xml.writeStartElement(QStringLiteral("playlist"));
  xml.writeAttribute(QStringLiteral("version"), QStringLiteral("1"));
  xml.writeAttribute(QStringLiteral("xmlns"), QStringLiteral("http://xspf.org/ns/0/"));

  xml.writeTextElement(QStringLiteral("title"), title);
  // Tells an older build which fields this one stored.
  xml.writeStartElement(QStringLiteral("meta"));
  xml.writeAttribute(QStringLiteral("rel"), dataRevisionRel());
  xml.writeCharacters(QString::number(kDataRevision));
  xml.writeEndElement();

  xml.writeStartElement(QStringLiteral("trackList"));

  for (const TrackItem &track : tracks) {
    xml.writeStartElement(QStringLiteral("track"));
    const QString loc = QUrl::fromLocalFile(track.filePath).toString(QUrl::FullyEncoded);
    xml.writeTextElement(QStringLiteral("location"), loc);
    if (!track.title.isEmpty()) {
      xml.writeTextElement(QStringLiteral("title"), track.title);
    }
    if (!track.artist.isEmpty()) {
      xml.writeTextElement(QStringLiteral("creator"), track.artist);
    }
    if (!track.album.isEmpty()) {
      xml.writeTextElement(QStringLiteral("album"), track.album);
    }
    if (track.durationMs > 0) {
      xml.writeTextElement(QStringLiteral("duration"), QString::number(track.durationMs));
    }
    xml.writeEndElement();
  }

  xml.writeEndElement();
  xml.writeEndElement();
  xml.writeEndDocument();

  return xml.hasError() ? QByteArray() : bytes;
}

bool XspfHandler::writePlaylist(const QString &filePath, const QString &title,
                                const QList<TrackItem> &tracks) {
  const QByteArray encoded = buildPlaylist(title, tracks);
  if (encoded.isEmpty()) {
    return false;
  }

  QFile existing(filePath);
  if (existing.open(QIODevice::ReadOnly) && existing.readAll() == encoded) {
    return true;
  }

  QFileInfo fi(filePath);
  QDir().mkpath(fi.dir().absolutePath());

  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly)) {
    return false;
  }
  return file.write(encoded) == encoded.size() && file.commit();
}
