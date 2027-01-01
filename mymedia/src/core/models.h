#pragma once
#include <common-qt/date_utils.h>

#include <QByteArray>
#include <QDateTime>
#include <QMetaType>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <QTimeZone>
#include <QUrl>
#include <QVector>
#include <optional>
#include <common-qt/json_store.h>
#include <common-qt/tag_names.h>
#include <common-qt/text_utils.h>
#include <common-qt/media_filename_parser.h>

using CommonUi::normalizeTags;
using CommonUi::sortTagList;

/// One play the daemon stored beside the last-watched fields. A peer's copy is a
/// local entry whose path another host owns, so it carries no host here; the
/// menu resolves it live through LAN discovery at click time.
struct ViewHistoryEntry {
  QString path;
  QDateTime at;
  std::optional<double> position;
  /// "local" or "torrent" describes playback mode; it is not the owning host.
  QString kind;
  /// Host that recorded this play; empty for older history entries.
  QString hostname;
  QString source;
  QString hash;
  std::optional<qint64> fileId;

  bool operator==(const ViewHistoryEntry &other) const = default;

  /// A torrent needs its hash and the index of the file inside it to resume the
  /// same stream; a report that knew only the hash still counts as a stream.
  bool isTorrentStream() const {
    if (kind.compare(QStringLiteral("torrent"), Qt::CaseInsensitive) == 0) {
      return true;
    }
    return kind.isEmpty() && (!hash.isEmpty() || fileId.has_value());
  }

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{
        field("path", &ViewHistoryEntry::path, false),
        field("at", &ViewHistoryEntry::at, false),
        field("position", &ViewHistoryEntry::position),
        field("kind", &ViewHistoryEntry::kind),
        field("hostname", &ViewHistoryEntry::hostname),
        field("source", &ViewHistoryEntry::source),
        field("hash", &ViewHistoryEntry::hash),
        field("file_id", &ViewHistoryEntry::fileId)};
    return fields;
  }
};

struct MediaItem {
  QString id;
  QString type;
  QString title;
  QString creator;
  QDateTime addedAt;
  std::optional<quint64> tvmazeId;

  std::optional<quint32> progress;
  std::optional<quint32> totalUnits;
  std::optional<quint32> nextReleaseUnit;
  std::optional<quint32> premiereStartedSeason;

  QString releaseDate;
  QString nextReleaseDate;
  QString premiereStartedDate;
  QString lastAirDate;
  QString unitName;
  QString status;
  QDateTime lastCheckedAt;
  /// When this item's own data actually changed: a user edit (notes, tags,
  /// progress, …), playback, or a provider refresh that altered metadata. The
  /// daemon derives it from its event journal and TVMaze sidecar; unlike
  /// `lastCheckedAt` it does not advance on every provider poll.
  QDateTime updatedAt;
  QDateTime completedAt;
  /// When the user last marked units watched (seasons, chapters, …). The daemon
  /// derives it from its event journal; a provider refresh never advances it.
  QDateTime progressUpdatedAt;
  /// Newest playback stored on the item by any host, so the view history
  /// survives a trimmed mpv log, a deleted directory or another machine.
  QDateTime lastWatchedAt;
  QString lastWatchedPath;
  /// Where playback of lastWatchedPath stopped, in seconds. The mpv log keeps
  /// only its newest entries, so this is how an episode that ended in the
  /// credits stays recognised after the log line is trimmed. Absent means the
  /// stop is unknown for that path.
  std::optional<double> lastWatchedPosition;
  QDateTime torrentLastWatchedAt;
  /// Torrent-relative path (folder and file) of the last streamed file, so the
  /// assigned season folder stays recognizable after the stream URL loses it.
  QString torrentLastWatchedPath;
  std::optional<double> torrentLastWatchedPosition;
  /// Written by the daemon from the player's report so the frame can reopen the stream.
  QString torrentLastWatchedSource;
  QString torrentLastWatchedHash;
  std::optional<qint64> torrentLastWatchedFileID;
  /// Plays the daemon stored, newest first. The last-watched fields above stay
  /// the source of truth for resuming; this only feeds the history menu.
  QList<ViewHistoryEntry> viewHistory;
  QString notes;
  QString synopsis;
  QString coverUrl;
  QStringList tags;
  QStringList genres;
  bool isBacklog = false;
  bool isIgnored = false;
  bool isDeleted = false;
  /// Opt-in: keep this show on the calendar and surface its premieres even when
  /// nothing of it has been watched.
  bool trackNextSeason = false;

  QString localPath;
  QStringList remoteHosts;

  QString collection;
  QString posterStatus;
  QString lastRead;
  bool kindleIgnored = false;

  // Provider scores and the AniList entry they belong to, overlaid by the
  // daemon. Derived data: read-only here, so a write never sends them back. An
  // absent score means the provider has none.
  std::optional<float> imdbRating;
  std::optional<qint64> imdbVotes;
  std::optional<float> anilistRating;
  std::optional<qint64> anilistVotes;
  std::optional<qint64> anilistId;
  std::optional<qint64> anilistSeason;

  // Daemon-evaluated rule badge and ordering fields, overlaid on every response.
  // Derived data: read-only here, so a write never sends it back. Absent when no
  // rule matched, which keeps the local evaluator as offline/optimistic fallback.
  bool hasDerivedEvaluation = false;
  int derivedPriority = 4;
  int derivedSortRank = 0;
  QString derivedRuleId;
  QString derivedBadgeText;
  QString derivedSubtitle;

  /// Drops a daemon-derived evaluation after a local change so the model
  /// recomputes it locally until the daemon answers.
  void clearDerivedEvaluation() {
    hasDerivedEvaluation = false;
    derivedPriority = 4;
    derivedSortRank = 0;
    derivedRuleId.clear();
    derivedBadgeText.clear();
    derivedSubtitle.clear();
  }

  static QString providerUrlForId(const QString &id) {
    if (id.startsWith("tt")) {
      return QStringLiteral("https://www.imdb.com/title/") + id + QStringLiteral("/");
    }
    if (id.startsWith(QStringLiteral("ol:"))) {
      return QStringLiteral("https://openlibrary.org/works/") + id.mid(3);
    }
    if (id.startsWith(QStringLiteral("igdb:"))) {
      return QStringLiteral("https://www.igdb.com/games/") + id.mid(5);
    }
    if (id.startsWith(QStringLiteral("al:manga:")) || id.startsWith(QStringLiteral("al:novel:"))) {
      return QStringLiteral("https://anilist.co/manga/") + id.mid(9);
    }
    return {};
  }

  QString providerUrl() const {
    const auto searchUrl = [](const QString &base, const QString &query) {
      return base + QString::fromUtf8(QUrl::toPercentEncoding(query.trimmed()));
    };
    if (isBook()) {
      if (id.startsWith(QStringLiteral("ol:"))) {
        return QStringLiteral("https://openlibrary.org/works/") + id.mid(3);
      }
      return searchUrl(QStringLiteral("https://openlibrary.org/search?q="), title);
    }
    if (isManga() || isNovel()) {
      bool ok = false;
      const qlonglong anilistId = id.section(':', -1).toLongLong(&ok);
      if (ok && anilistId > 0) {
        return QStringLiteral("https://anilist.co/manga/%1").arg(anilistId);
      }
      return searchUrl(QStringLiteral("https://anilist.co/search/manga?search="), title);
    }
    if (isGame()) {
      return searchUrl(QStringLiteral("https://www.igdb.com/search?q="), title);
    }
    return QStringLiteral("https://www.imdb.com/title/%1/").arg(id);
  }

  QString providerDisplayName() const {
    if (isBook())
      return QStringLiteral("OpenLibrary");
    if (isManga() || isNovel())
      return QStringLiteral("AniList");
    if (isGame())
      return QStringLiteral("IGDB");
    return QStringLiteral("IMDb");
  }

  bool isMovie() const { return type == "movie"; }
  bool isTV() const { return type == "tv"; }
  bool isBook() const { return type == "book"; }
  bool isManga() const { return type == "manga"; }
  bool isNovel() const { return type == "novel"; }
  bool isGame() const { return type == "game"; }
  /// Whether an item type belongs to the reading list. Static so models that
  /// only carry the type role can apply the same rule.
  static bool isReadingType(const QString &itemType) {
    return itemType == "book" || itemType == "manga" || itemType == "novel";
  }
  bool isReading() const { return isReadingType(type); }

  /// Progress past zero; a reset stores zero rather than clearing the field.
  bool hasWatchedUnits() const { return progress.value_or(0) > 0; }
  /// A counted total the provider supplied; zero means the count is unknown.
  bool hasUnitCount() const { return totalUnits.value_or(0) > 0; }

  QString unitNameOrDefault() const {
    if (!unitName.trimmed().isEmpty()) {
      return unitName;
    }
    if (isTV())
      return QStringLiteral("Season");
    if (isManga())
      return QStringLiteral("Chapter");
    if (isNovel())
      return QStringLiteral("Volume");
    if (isBook())
      return QStringLiteral("Page");
    return QStringLiteral("Unit");
  }

  QDateTime lastWatchedMark() const {
    QDateTime mark = progressUpdatedAt;
    for (const QDateTime &stamp : {completedAt, lastWatchedAt}) {
      if (stamp.isValid() && (!mark.isValid() || stamp.toUTC() > mark.toUTC())) {
        mark = stamp.toUTC();
      }
    }
    if (!mark.isValid() && hasWatchedUnits() && updatedAt.isValid()) {
      mark = updatedAt.toUTC();
    }
    return mark;
  }

  static bool hasUsableReleaseDate(const QString &date) {
    return !date.isEmpty() && CommonUi::Dates::day(date).isValid();
  }

  /// True while the title's release date is still in the future (or an
  /// unstarted series only has a future next-release date).
  bool isUnreleased(const QDate &today = CommonUi::Dates::today()) const {
    if (hasUsableReleaseDate(releaseDate) && CommonUi::Dates::day(releaseDate) > today) {
      return true;
    }
    return !hasUsableReleaseDate(releaseDate) && hasUsableReleaseDate(nextReleaseDate) &&
           CommonUi::Dates::day(nextReleaseDate) > today && !hasUnitCount();
  }

  bool hasSeasonAiredAfterMark() const {
    const QDate aired = CommonUi::Dates::day(lastAirDate);
    if (!aired.isValid()) {
      return false;
    }
    const QDateTime mark = lastWatchedMark();
    return mark.isValid() && aired > mark.toUTC().date();
  }

  int priority() const {
    const quint32 watched = progress.value_or(0);
    const quint32 latest = totalUnits.value_or(0);

    if (!isMovie() && isTV() && !isBacklog && hasUnacknowledgedPremiere()) {
      return 1;
    }
    if (isTV() && latest == watched + 1 && watched > 0 && !isBacklog &&
        hasSeasonAiredAfterMark()) {
      return 0;
    }
    if (isWatched()) {
      return 4;
    }
    if (isBacklog) {
      return 2;
    }
    if (isTV() && latest > watched) {
      return 3;
    }
    if (isMovie()) {
      if (!completedAt.isValid()) {
        return 3;
      }
    } else if (isReading() || isGame()) {
      return isInProgress() ? 0 : 3;
    } else if (watched == 0) {
      return 3;
    }
    return 4;
  }

  bool hasNewSeason() const { return isTV() && priority() == 0; }
  bool hasTrackedSeasonAired() const {
    if (!isTV() || !trackNextSeason || !premiereStartedSeason.has_value()) {
      return false;
    }
    return premiereStartedSeason.value() > progress.value_or(0);
  }

  bool hasIncomingPremiere() const { return isTV() && priority() == 1; }
  bool isBacklogShow() const { return priority() == 2; }
  bool isPending() const { return priority() <= 3; }

  bool hasUnacknowledgedPremiere() const {
    if (!isTV()) {
      return false;
    }
    const quint32 watched = progress.value_or(0);
    const quint32 latest = totalUnits.value_or(0);

    if (premiereStartedSeason.has_value()) {
      const quint32 started = premiereStartedSeason.value();
      const bool firstSeasonStarted = watched == 0 && started == 1 && latest >= 1;
      const bool returningSeasonStarted =
          watched > 0 && started == watched + 1 && latest >= started;
      if (firstSeasonStarted || returningSeasonStarted) {
        return true;
      }
    }

    if (!hasUsableReleaseDate(nextReleaseDate)) {
      return false;
    }

    const quint32 next = nextReleaseUnit.value_or(0);
    const bool firstSeasonUpcoming = watched == 0 && latest == 0 && (next == 0 || next == 1);
    const bool returningSeasonUpcoming =
        watched > 0 && watched == latest && (next == 0 || next == watched + 1);
    return firstSeasonUpcoming || returningSeasonUpcoming;
  }

  bool premiereHasStarted(const QDate &today = CommonUi::Dates::today()) const {
    if (!premiereStartedSeason.has_value() || premiereStartedDate.isEmpty()) {
      return false;
    }
    const QDate premiereDate = CommonUi::Dates::day(premiereStartedDate);
    return premiereDate.isValid() && premiereDate <= today;
  }

  quint32 premiereSeasonForDisplay() const {
    if (premiereStartedSeason.has_value() && hasUnacknowledgedPremiere()) {
      return premiereStartedSeason.value();
    }
    if (nextReleaseUnit.has_value() && hasUnacknowledgedPremiere()) {
      return nextReleaseUnit.value();
    }
    return totalUnits.value_or(0);
  }

  bool isCompleted() const {
    // A show's season counters are authoritative: a completion mark from when
    // season 3 was the newest must not read as finished once the app knows
    // season 4 exists, even though the old completedAt is still set. Other
    // media keep an explicit completedAt, where marking a partial page or
    // chapter count complete is deliberate.
    const bool hasCounter = hasUnitCount() && progress.has_value();
    if (isTV() && hasCounter) {
      return progress.value() >= totalUnits.value();
    }
    if (completedAt.isValid()) {
      return true;
    }
    return hasCounter && progress.value() >= totalUnits.value();
  }

  bool isWatched() const { return isCompleted(); }

  QDateTime lastReadAt() const {
    if (lastRead.isEmpty()) {
      return {};
    }
    QDateTime parsed = CommonUi::Dates::instant(lastRead);
    if (!parsed.isValid()) {
      const QDate date = CommonUi::Dates::day(lastRead);
      if (date.isValid()) {
        parsed = QDateTime(date, QTime(0, 0), QTimeZone::UTC);
      }
    }
    return parsed;
  }

  bool hasPlaybackHistory() const {
    return lastWatchedAt.isValid() || !lastWatchedPath.isEmpty() ||
           torrentLastWatchedAt.isValid() || !torrentLastWatchedPath.isEmpty() ||
           hasWatchedUnits();
  }

  QString lastPlayedPath() const {
    return lastWatchedPath.trimmed().isEmpty() ? torrentLastWatchedPath : lastWatchedPath;
  }

  bool hasTorrentPlayback() const {
    return torrentLastWatchedAt.isValid() || !torrentLastWatchedPath.trimmed().isEmpty();
  }

  /// A stream URL alone names no torrent, so reopening one needs the hash or the
  /// magnet plus the file id. Same rule the stream resume applies.
  bool hasResumableTorrentPlayback() const {
    if (!hasTorrentPlayback() || torrentLastWatchedFileID.value_or(0) <= 0) {
      return false;
    }
    return !torrentLastWatchedHash.trimmed().isEmpty() ||
           !torrentLastWatchedSource.trimmed().isEmpty();
  }

  bool hasLocalPlayback() const {
    return lastWatchedAt.isValid() || !lastWatchedPath.trimmed().isEmpty();
  }

  bool lastPlayedIsTorrent() const {
    if (!hasTorrentPlayback()) {
      return false;
    }
    if (!hasLocalPlayback()) {
      return true;
    }
    if (!torrentLastWatchedAt.isValid()) {
      return false;
    }
    if (!lastWatchedAt.isValid()) {
      return true;
    }
    return torrentLastWatchedAt >= lastWatchedAt;
  }

  quint32 lastPlayedSeason() const {
    const auto parsed = CommonUi::MediaFilenameParser::parseSeasonEpisode(lastPlayedPath());
    return parsed.isValid() ? static_cast<quint32>(parsed.season) : 0;
  }

  bool isWatchingLatestSeason() const {
    if (!isTV()) {
      return false;
    }
    const quint32 latest = totalUnits.value_or(0);
    const quint32 played = lastPlayedSeason();
    return latest > 0 && played > 0 && played >= latest;
  }

  bool isInProgress() const {
    if (isCompleted()) {
      return false;
    }
    if (isReading()) {
      return hasWatchedUnits();
    }
    if (isGame()) {
      return status.compare(QStringLiteral("Playing"), Qt::CaseInsensitive) == 0;
    }
    return false;
  }

  bool isGameStatusEditable() const { return isGame(); }

  QString progressSummary() const {
    if (!progress.has_value() && !totalUnits.has_value()) {
      return {};
    }
    const QString unit = unitNameOrDefault();
    const QString current = progress.has_value() ? QString::number(progress.value()) : QString("0");
    if (totalUnits.has_value()) {
      return QString("%1 %2 / %3").arg(unit, current, QString::number(totalUnits.value()));
    }
    return QString("%1 %2").arg(unit, current);
  }

  // DATA CONTRACT: wire and on-disk names (openapi.yaml, journal payloads).
  // Renaming or dropping one silently discards that value on write; additive only.
  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("id", &MediaItem::id, false),
                   field("type", &MediaItem::type, false),
                   field("title", &MediaItem::title, false),
                   field("creator", &MediaItem::creator),
                   field("added_at", &MediaItem::addedAt, false),
                   field("tvmaze_id", &MediaItem::tvmazeId),
                   field("progress", &MediaItem::progress),
                   field("total_units", &MediaItem::totalUnits),
                   field("next_release_unit", &MediaItem::nextReleaseUnit),
                   field("premiere_started_season", &MediaItem::premiereStartedSeason),
                   field("release_date", &MediaItem::releaseDate),
                   field("next_release_date", &MediaItem::nextReleaseDate),
                   field("premiere_started_date", &MediaItem::premiereStartedDate),
                   field("last_air_date", &MediaItem::lastAirDate),
                   field("unit_name", &MediaItem::unitName),
                   field("status", &MediaItem::status),
                   field("last_checked_at", &MediaItem::lastCheckedAt),
                   field("updated_at", &MediaItem::updatedAt),
                   field("completed_at", &MediaItem::completedAt),
                   field("progress_updated_at", &MediaItem::progressUpdatedAt),
                   field("last_watched_at", &MediaItem::lastWatchedAt),
                   field("last_watched_path", &MediaItem::lastWatchedPath),
                   field("last_watched_position", &MediaItem::lastWatchedPosition),
                   field("torrent_last_watched_at", &MediaItem::torrentLastWatchedAt),
                   field("torrent_last_watched_path", &MediaItem::torrentLastWatchedPath),
                   field("torrent_last_watched_position", &MediaItem::torrentLastWatchedPosition),
                   field("torrent_last_watched_source", &MediaItem::torrentLastWatchedSource),
                   field("torrent_last_watched_hash", &MediaItem::torrentLastWatchedHash),
                   field("torrent_last_watched_file_id", &MediaItem::torrentLastWatchedFileID),
                   field("view_history", &MediaItem::viewHistory),
                   field("notes", &MediaItem::notes),
                   field("synopsis", &MediaItem::synopsis),
                   field("cover_url", &MediaItem::coverUrl),
                   field("remote_hosts", &MediaItem::remoteHosts),
                   field("tags", &MediaItem::tags),
                   field("genres", &MediaItem::genres),
                   field("is_backlog", &MediaItem::isBacklog),
                   field("is_ignored", &MediaItem::isIgnored),
                   field("is_deleted", &MediaItem::isDeleted),
                   field("track_next_season", &MediaItem::trackNextSeason),
                   field("collection", &MediaItem::collection),
                   field("poster_status", &MediaItem::posterStatus),
                   field("last_read", &MediaItem::lastRead),
                   field("kindle_ignored", &MediaItem::kindleIgnored),
                   field("imdb_rating", &MediaItem::imdbRating),
                   field("imdb_votes", &MediaItem::imdbVotes),
                   field("anilist_rating", &MediaItem::anilistRating),
                   field("anilist_votes", &MediaItem::anilistVotes),
                   field("anilist_id", &MediaItem::anilistId),
                   field("anilist_season", &MediaItem::anilistSeason)};
    return fields;
  }

  static MediaItem fromJsonObject(const QJsonObject &obj) {
    MediaItem item = CommonUi::JsonMapping::fromObject<MediaItem>(obj, jsonFields());
    // Resolved by the daemon from the marked media folders; read-only here so
    // it is never sent back and persisted as item metadata.
    item.localPath = obj.value(QStringLiteral("local_path")).toString();
    const QJsonObject derived = obj.value(QStringLiteral("derived")).toObject();
    if (!derived.isEmpty() && derived.contains(QStringLiteral("rule_id"))) {
      item.hasDerivedEvaluation = true;
      item.derivedRuleId = derived.value(QStringLiteral("rule_id")).toString();
      item.derivedPriority = derived.value(QStringLiteral("priority")).toInt(4);
      item.derivedSortRank = derived.value(QStringLiteral("sort_rank")).toInt(0);
      item.derivedBadgeText = derived.value(QStringLiteral("badge_text")).toString();
      item.derivedSubtitle = derived.value(QStringLiteral("subtitle")).toString();
    }
    item.tags = normalizeTags(item.tags);
    return item;
  }

  QJsonObject toJsonObject(bool includeCacheFields = false) const {
    MediaItem item = *this;
    if (item.creator.trimmed().isEmpty())
      item.creator.clear();
    if (!item.addedAt.isValid())
      item.addedAt = QDateTime::currentDateTimeUtc();
    item.tags = normalizeTags(item.tags);
    QJsonObject object = CommonUi::JsonMapping::toObject(item, jsonFields());
    if (!includeCacheFields) {
      // Provider data is overlaid by the daemon on read, so a create or patch
      // body never carries it back.
      for (const char *key : {"imdb_rating", "imdb_votes", "anilist_rating", "anilist_votes",
                              "anilist_id", "anilist_season"}) {
        object.remove(QLatin1String(key));
      }
      return object;
    }
    if (hasDerivedEvaluation) {
      QJsonObject derived;
      derived.insert(QStringLiteral("rule_id"), derivedRuleId);
      derived.insert(QStringLiteral("priority"), derivedPriority);
      derived.insert(QStringLiteral("sort_rank"), derivedSortRank);
      derived.insert(QStringLiteral("badge_text"), derivedBadgeText);
      derived.insert(QStringLiteral("subtitle"), derivedSubtitle);
      object.insert(QStringLiteral("derived"), derived);
    }
    return object;
  }
};

/// AniList's status vocabulary mapped to the values the daemon stores for an
/// item. An unknown answer leaves the status empty rather than guessing.
inline QString mediaStatusFromAniList(const QString &status) {
  if (status == QLatin1String("RELEASING")) {
    return QStringLiteral("Running");
  }
  if (status == QLatin1String("FINISHED")) {
    return QStringLiteral("Ended");
  }
  if (status == QLatin1String("NOT_YET_RELEASED")) {
    return QStringLiteral("Upcoming");
  }
  return {};
}

inline QPair<int, int> seasonEpisodeNumbersFromPath(const QString &path) {
  const auto se = CommonUi::MediaFilenameParser::parseSeasonEpisode(path);
  return se.isValid() ? QPair<int, int>(se.season, se.episode) : QPair<int, int>(0, 0);
}

/// Season/episode code ("S01E02") for a played path; empty when the name
/// carries no numbering, so callers can tell "no episode" from S1E1.
inline QString seasonEpisodeCodeFromPath(const QString &path) {
  return CommonUi::MediaFilenameParser::parseSeasonEpisode(path).code();
}

inline QDateTime initialWatchedAt(const MediaItem &item, const QDateTime &fallback = QDateTime()) {
  QDate date = QDate::fromString(item.lastAirDate, Qt::ISODate);
  if (date.isValid()) {
    return QDateTime(date, QTime(0, 0), QTimeZone::UTC);
  }
  if (fallback.isValid()) {
    return fallback.toUTC();
  }
  return QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC);
}

struct ImdbSearchResult {
  QString imdbId;
  QString title;
  QString type;
  int year = 0;
  QString cast;
  QString imageUrl;
  bool isMovie = false;
};

/// A film or series connected to a watched title; `relation` is prequel, sequel,
/// spinoff, parent or franchise.
struct RelatedTitle {
  QString id;
  QString title;
  QString relation;
  int year = 0;
  QString type; // "movie", "tv", "game", "short" or "video"
  QString posterUrl;
  /// "YYYY-MM-DD" when the provider answered a day; empty otherwise.
  QString releaseDate;
  /// Zero when the provider has no score for the title.
  double imdbRating = 0.0;
  qint64 imdbVotes = 0;

  bool isPrequel() const { return relation.compare(QStringLiteral("prequel"), Qt::CaseInsensitive) == 0; }
  bool isSequel() const { return relation.compare(QStringLiteral("sequel"), Qt::CaseInsensitive) == 0; }
  /// A spin-off and the show it came from are the same relation from either side.
  bool isSpinoff() const {
    return relation.compare(QStringLiteral("spinoff"), Qt::CaseInsensitive) == 0 ||
           relation.compare(QStringLiteral("parent"), Qt::CaseInsensitive) == 0;
  }
  bool isFranchise() const {
    return relation.compare(QStringLiteral("franchise"), Qt::CaseInsensitive) == 0;
  }

  // Wire names from RelatedTitle in openapi.yaml.
  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{field("id", &RelatedTitle::id, false),
                                          field("title", &RelatedTitle::title, false),
                                          field("relation", &RelatedTitle::relation, false),
                                          field("year", &RelatedTitle::year),
                                          field("type", &RelatedTitle::type),
                                          field("poster_url", &RelatedTitle::posterUrl),
                                          field("release_date", &RelatedTitle::releaseDate),
                                          field("imdb_rating", &RelatedTitle::imdbRating),
                                          field("imdb_votes", &RelatedTitle::imdbVotes)};
    return fields;
  }
};

struct RelatedItem {
  QString sourceId;
  QString sourceTitle;
  QString id;
  QString title;
  QString relation;
  QString type;
  QString posterUrl;
  QString releaseDate; // "YYYY-MM-DD", or "YYYY" when only the year is known
  /// The tracked title's own poster, resolved by the daemon like the related
  /// one: the panel downloads bytes and never runs a poster lookup itself.
  QString sourcePosterUrl;

  // Wire names from RelatedItem in openapi.yaml.
  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{field("source_id", &RelatedItem::sourceId, false),
                                          field("source_title", &RelatedItem::sourceTitle, false),
                                          field("id", &RelatedItem::id, false),
                                          field("title", &RelatedItem::title, false),
                                          field("relation", &RelatedItem::relation, false),
                                          field("type", &RelatedItem::type),
                                          field("poster_url", &RelatedItem::posterUrl),
                                          field("source_poster_url", &RelatedItem::sourcePosterUrl),
                                          field("release_date", &RelatedItem::releaseDate, false)};
    return fields;
  }
};

struct BookSearchResult {
  QString id; // "ol:<WorkOrEditionID>"
  QString title;
  QString author;
  int firstPublishYear = 0;
  int pageCount = 0;
  QString coverUrl;
};

struct GameSearchResult {
  QString id; // "igdb:<ID>"
  QString title;
  QString creator;
  QString releaseDate;
  QString coverUrl;
  QString summary;
  QStringList platforms;
  QStringList genres;
  double rating = 0.0;
};

/// One mytoolbox node discovered on the local network, as reported by this
/// host's watchlist daemon.
struct WatchlistLANPeer {
  QString hostname;
  QString address;
  int port = 0;
  bool serving = false;
};

/// Health of one recurring daemon job (calendar refresh, AniList/TVmaze
/// background sync, …). A job that has failed `consecutiveFailures` times is
/// reported as a persistent warning by the watchlist widget.
struct WatchlistJobHealth {
  QString name;
  QString status;
  QString message;
  int consecutiveFailures = 0;
  QDateTime failingSince;
};

Q_DECLARE_METATYPE(WatchlistJobHealth)
