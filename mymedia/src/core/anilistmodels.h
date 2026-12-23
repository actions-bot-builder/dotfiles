#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QHash>
#include <QList>
#include <optional>

// AniList media, recommendation, airing and relation models.

struct AniListMediaSearchResult {
  /// Watchlist id (\"al:manga:123\" / \"al:novel:123\"), assigned by the daemon.
  QString id;
  QString format;
  QString title;
  QString coverUrl;
  QString description;
  QString status;
  QString startDate; // YYYY-MM-DD when fully known
  int chapters = 0;
  int volumes = 0;
  QStringList genres;
};

struct AniListRecommendation {
  quint64 id = 0;
  quint64 idMal = 0;
  QString siteUrl;
  QString titleRomaji;
  QString titleEnglish;
  QString coverImageMediumUrl;
  int averageScore = 0;
  int rating = 0;
  QString format;
  QStringList genres;
  bool inWatchlist = false;
  QString targetUrl;
};

struct AniListAnimeNode {
  quint64 id = 0;
  quint64 idMal = 0;
  QString titleRomaji;
  QString titleEnglish;
  QString siteUrl;
  QString format;
  int episodes = 0;
  QString status;
  QString startDate;
  QString coverImage;

  QString displayTitle() const {
    return titleEnglish.trimmed().isEmpty() ? titleRomaji.trimmed() : titleEnglish.trimmed();
  }
  bool isReadingFormat() const {
    return format == QStringLiteral("MANGA") || format == QStringLiteral("NOVEL") ||
           format == QStringLiteral("ONE_SHOT");
  }
  bool isSeriesFormat() const {
    return format == QStringLiteral("TV") || format == QStringLiteral("TV_SHORT") ||
           format == QStringLiteral("ONA");
  }
  bool isVideoFormat() const {
    return isSeriesFormat() || format == QStringLiteral("MOVIE") ||
           format == QStringLiteral("OVA") || format == QStringLiteral("SPECIAL");
  }
  bool isReleasing() const { return status == QLatin1String("RELEASING"); }
};

/// One episode of AniList's airing schedule: when it airs and how long until
/// then. `airingAt` is Unix seconds in UTC.
struct AniListAiringEpisode {
  int episode = 0;
  qint64 airingAt = 0;
  qint64 timeUntilAiring = 0;

  QDateTime airDate() const { return QDateTime::fromSecsSinceEpoch(airingAt).toUTC(); }
};

/// AniList's airing schedule for an airing anime: the next episode and the ones
/// after it. A title with no schedule yet yields an empty one.
struct AniListAiringSchedule {
  quint64 id = 0;
  quint64 idMal = 0;
  QString title;
  QString status;
  QString format;
  int episodes = 0;
  std::optional<AniListAiringEpisode> next;
  QList<AniListAiringEpisode> upcoming;

  bool isEmpty() const { return !next.has_value() && upcoming.isEmpty(); }
  int announcedEpisode() const {
    if (!upcoming.isEmpty()) {
      return upcoming.last().episode;
    }
    return next.has_value() ? next->episode : 0;
  }
};

struct AnimeWatchOrderTimeline {
  AniListAnimeNode selected;
  QList<AniListAnimeNode> mainStoryline;
  QList<AniListAnimeNode> sideStories;
  QHash<quint64, quint64> sideStoryAnchorById;
  QList<AniListAnimeNode> alternatives;
  QList<AniListAnimeNode> summaries;
  /// Manga/novel adaptations and sources, shown separately from the anime
  /// timeline but still tracked and marked NEW like any other linked entry.
  QList<AniListAnimeNode> readingSources;
};
