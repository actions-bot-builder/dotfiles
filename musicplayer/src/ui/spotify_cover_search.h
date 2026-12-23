#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QJsonObject;
class QNetworkAccessManager;
class QNetworkReply;

/// Anonymous Spotify track search for cover art. Spotify's web player keeps its
/// access token behind a TOTP secret and a per-build persisted GraphQL hash, so
/// this resolves both from the deployed bundles before querying pathfinder.
class SpotifyCoverSearch : public QObject {
  Q_OBJECT
public:
  struct Result {
    QString key;
    QString thumbnailUrl;
    QString fullSizeUrl;
    QString label;
    QString tooltip;
  };

  struct ArtistResult {
    QString spotifyId;
    QString url;
    QString imageUrl;
    QString name;
  };

  struct ArtistMatchResult {
    bool found = false;
    QString spotifyId;
    QString name;
    QString url;
    QString imageUrl;
    /// The matched track as Spotify labels it, "<artists> - <title>", so a
    /// picker can show which track the artist actually has.
    QString trackLabel;
  };

  using Done = std::function<void(QList<Result> results, const QString &error)>;
  using ArtistDone = std::function<void(QList<ArtistResult> results, const QString &error)>;
  using ArtistMatchDone = std::function<void(const ArtistMatchResult &result, const QString &error)>;
  using ArtistsMatchDone =
      std::function<void(QList<ArtistMatchResult> results, const QString &error)>;

  explicit SpotifyCoverSearch(QNetworkAccessManager *network, QObject *parent = nullptr);

  void search(const QString &term, int limit, Done done);
  void searchArtists(const QString &term, int limit, ArtistDone done);
  /// Searches Spotify for `artistName` + `songTitle` and returns a match only
  /// when a Spotify artist matching `artistName` has `songTitle` among its
  /// matching tracks or discography.
  void matchArtistWithTrack(const QString &artistName, const QString &songTitle,
                            ArtistMatchDone done);
  /// Like matchArtistWithTrack(), but returns every artist credited on a
  /// matching track, so a dialog can prefer all candidates that actually have
  /// the song rather than a single name match.
  void matchArtistsWithTrack(const QString &artistName, const QString &songTitle,
                             ArtistsMatchDone done);
  static QList<ArtistResult> parseArtistResults(const QByteArray &payload);
  /// Matches whose track credits do not contain `artistName` are dropped: a
  /// different artist's song with the same title is not this artist's track.
  /// The artist that names the track comes first.
  static QList<ArtistMatchResult> matchArtistsInSearchPayload(const QByteArray &payload,
                                                              const QString &artistName,
                                                              const QString &songTitle);
  static bool trackTitleMatches(const QString &spotifyTitle, const QString &localTitle);
  static bool artistNameMatches(const QString &spotifyArtistName, const QString &localArtistName);
  static ArtistMatchResult matchArtistInSearchPayload(const QByteArray &payload,
                                                      const QString &artistName,
                                                      const QString &songTitle);
  static bool artistOverviewHasTrackTitle(const QByteArray &payload, const QString &songTitle,
                                          QString *imageUrl = nullptr);

private:
  enum class SearchReplyStatus { Ready, Retried, Failed };
  SearchReplyStatus consumeSearchReply(QNetworkReply *reply, QByteArray *body,
                                       QJsonObject *document);
  bool ensureCredentialsForSearch();
  void initialize();
  void fetchHome();
  void fetchWebPlayer(const QString &url);
  void fetchSearchChunk();
  void fetchToken();
  void fetchClientToken();
  void runSearch();
  void finishInitialization();
  void finishWithError(const QString &error);
  void fail(const QString &error);
  void resetCredentials();

  QNetworkReply *get(const QUrl &url);
  QNetworkReply *postJson(const QUrl &url, const QByteArray &body,
                          const QList<QPair<QByteArray, QByteArray>> &headers);

  QNetworkAccessManager *m_network;
  bool m_ready = false;
  bool m_initializing = false;
  bool m_retried = false;
  bool m_artistSearch = false;

  QString m_clientVersion;
  QString m_clientId;
  QString m_totpSecret;
  int m_totpVersion = 0;
  QString m_searchHash;
  QString m_accessToken;
  QString m_clientToken;
  qint64 m_tokenExpiryMs = 0;
  QStringList m_chunkCandidates;
  int m_chunkIndex = 0;

  void runArtistMatch();
  void fetchArtistOverview(const QString &spotifyId,
                           std::function<void(const QByteArray &body, const QString &error)> done);
  void verifyArtistCandidates(QList<ArtistResult> candidates, int index, const QString &songTitle,
                              quint64 id, ArtistMatchDone done);

  QString m_artistOverviewHash;
  QString m_searchTerm;
  QString m_matchArtist;
  QString m_matchTitle;
  bool m_matchMode = false;
  bool m_matchAllMode = false;
  int m_searchLimit = 0;
  quint64 m_searchId = 0;
  Done m_pendingDone;
  ArtistDone m_pendingArtistDone;
  ArtistMatchDone m_pendingMatchDone;
  ArtistsMatchDone m_pendingArtistsMatchDone;
};
