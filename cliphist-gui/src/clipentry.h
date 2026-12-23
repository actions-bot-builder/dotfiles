#pragma once

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QMetaType>
#include <QRegularExpression>
#include <QString>
#include <optional>

// Clipboard history entry data model.

struct ClipEntry {
  QByteArray rawLine;
  QString entryId;
  QString displayText;
  QString displayTextLower;
  QString fullText;
  QString fullTextLower;
  bool isBinary = false;
  QString imageFormat;
  bool isColor = false;
  QColor color;
  bool isPinned = false;
  bool isSongUrl = false;
  QString songUrl;

  ClipEntry() = default;
  ClipEntry(QByteArray raw, QString id, QString text, QString textLower, bool binary = false,
            QString format = QString(), bool colorFlag = false, QColor col = QColor(),
            QString fullLower = QString(), bool pinned = false, bool songFlag = false,
            QString songUrlText = QString(), QString full = QString())
      : rawLine(std::move(raw)), entryId(std::move(id)), displayText(std::move(text)),
        displayTextLower(std::move(textLower)), fullText(std::move(full)),
        fullTextLower(std::move(fullLower)), isBinary(binary), imageFormat(std::move(format)),
        isColor(colorFlag), color(std::move(col)), isPinned(pinned), isSongUrl(songFlag),
        songUrl(std::move(songUrlText)) {}
};

Q_DECLARE_METATYPE(ClipEntry)
Q_DECLARE_METATYPE(QList<ClipEntry>)

/// Returns the trimmed URL when the clipboard entry is a Spotify track or a
/// SoundCloud link supported by bin/song_downloader.sh.
inline std::optional<QString> parseSongUrl(const QString &text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > 2048 || trimmed.contains(QRegularExpression(R"(\s)"))) {
    return std::nullopt;
  }

  static const QRegularExpression spotifyTrack(
      R"(^https?://open\.spotify\.com/(?:[^/?#\s]+/)*track/[A-Za-z0-9]+(?:[?#]\S*)?$)",
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression soundCloud(
      R"(^https?://(?:[A-Za-z0-9_-]+\.)?soundcloud\.com/[^\s]+$)",
      QRegularExpression::CaseInsensitiveOption);

  if (spotifyTrack.match(trimmed).hasMatch() || soundCloud.match(trimmed).hasMatch()) {
    return trimmed;
  }
  return std::nullopt;
}
