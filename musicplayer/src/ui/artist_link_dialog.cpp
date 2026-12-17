// Search and link Spotify artist profiles, including direct profile URLs.
#include "cover_search_dialog.h"

#include "../metadata/tag_reader.h"
#include "config.h"
#include "spotify_cover_search.h"
#include "spotify_link_launcher.h"

#include <common-qt/prelude.h>
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

#include <QNetworkReply>
#include <QNetworkRequest>

#include <utility>


namespace {

using ArtistResult = SpotifyCoverSearch::ArtistResult;
using ArtistMatchResult = SpotifyCoverSearch::ArtistMatchResult;

constexpr int kArtistImageKeyRole = Qt::UserRole + 2;

/// The square avatar the picker draws, the row inset around it, and the row
/// height that inset was designed for.
constexpr int kArtistAvatarSize = 48;
constexpr int kArtistRowMargin = 4;
constexpr int kArtistRowMinHeight = 64;

/// A row in the artist picker: thumbnail, name, optional "matches song" note and
/// an Open profile button that works without selecting the artist.
class ArtistPickerRow : public QWidget {
public:
  ArtistPickerRow(QListWidget *list, QListWidgetItem *item, const QString &name,
                  const QString &matchText, const QString &profileUrl,
                  std::function<void()> onActivated, QWidget *parent = nullptr)
      : QWidget(parent), m_list(list), m_item(item), m_onActivated(std::move(onActivated)) {
    setObjectName(QStringLiteral("artistPickerRow"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(4, 4, 6, 4);
    layout->setSpacing(8);

    m_avatar = new QLabel(this);
    m_avatar->setObjectName(QStringLiteral("artistPickerAvatar"));
    m_avatar->setFixedSize(kArtistAvatarSize, kArtistAvatarSize);
    m_avatar->setAlignment(Qt::AlignCenter);
    m_avatar->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    layout->addWidget(m_avatar, 0, Qt::AlignVCenter);

    auto *nameLabel = new QLabel(name, this);
    nameLabel->setObjectName(QStringLiteral("artistPickerName"));
    nameLabel->setTextFormat(Qt::PlainText);
    nameLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    nameLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    CommonUi::setTextStyle(nameLabel,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Base});
    layout->addWidget(nameLabel, 1, Qt::AlignVCenter);

    if (!matchText.isEmpty()) {
      auto *matchLabel = new QLabel(matchText, this);
      matchLabel->setObjectName(QStringLiteral("artistPickerMatch"));
      matchLabel->setTextFormat(Qt::PlainText);
      matchLabel->setToolTip(matchText);
      matchLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
      CommonUi::setTextStyle(matchLabel,
                             {CommonUi::ColorRole::WarningText, CommonUi::FontScale::Xs});
      layout->addWidget(matchLabel, 0, Qt::AlignRight | Qt::AlignVCenter);
    }

    auto *openButton = new QPushButton(QStringLiteral("Open profile"), this);
    openButton->setObjectName(QStringLiteral("openArtistProfileButton"));
    CommonUi::setStyleVariant(openButton, CommonUi::StyleVariant::Compact);
    openButton->setCursor(Qt::PointingHandCursor);
    openButton->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(openButton, 0, Qt::AlignVCenter);
    connect(openButton, &QPushButton::clicked, this, [this, profileUrl]() {
      m_list->setCurrentItem(m_item);
      if (!profileUrl.isEmpty()) {
        SpotifyLinkLauncher::openArtistUrl(profileUrl);
      }
    });
    // The row covers its item, so the item's own selected background never
    // shows; repaint whenever the selection moves.
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this]() { update(); });
  }

  void setAvatar(const QPixmap &pixmap) {
    if (pixmap.isNull()) {
      m_avatar->clear();
      return;
    }
    m_avatar->setPixmap(
        pixmap.scaled(m_avatar->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
  }

  /// The row cannot be shorter than its avatar plus the inset around it.
  QSize minimumSizeHint() const override {
    return QSize(QWidget::minimumSizeHint().width(),
                 qMax(QWidget::minimumSizeHint().height(),
                      kArtistAvatarSize + 2 * kArtistRowMargin));
  }

protected:
  /// The selected row is a step brighter than a selected list item, because the
  /// thumbnail and the match note make the row the one thing to look at.
  void paintEvent(QPaintEvent *) override {
    if (!m_list || m_list->currentItem() != m_item) {
      return;
    }
    QPainter painter(this);
    painter.fillRect(rect(), CommonUi::themeColor(CommonUi::ColorRole::SelectionHover));
  }

  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      m_list->setCurrentItem(m_item);
    }
    QWidget::mousePressEvent(event);
  }

  void mouseDoubleClickEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      m_list->setCurrentItem(m_item);
      if (m_onActivated) {
        m_onActivated();
      }
    }
    QWidget::mouseDoubleClickEvent(event);
  }

private:
  QListWidget *m_list = nullptr;
  QListWidgetItem *m_item = nullptr;
  QLabel *m_avatar = nullptr;
  std::function<void()> m_onActivated;
};

/// Matched artists come first. A match absent from the name search is inserted:
/// Spotify may know the artist under a spelling the search did not return.
QList<ArtistResult> annotateArtistResults(const QList<ArtistResult> &results,
                                          const QList<ArtistMatchResult> &matches) {
  if (matches.isEmpty()) {
    return results;
  }

  QSet<QString> matchedIds;
  QSet<QString> presentIds;
  for (const ArtistMatchResult &match : matches) {
    matchedIds.insert(match.spotifyId);
  }
  for (const ArtistResult &result : results) {
    presentIds.insert(result.spotifyId);
  }

  QList<ArtistResult> annotated;
  annotated.reserve(results.size() + matches.size());
  for (const ArtistMatchResult &match : matches) {
    if (!presentIds.contains(match.spotifyId)) {
      annotated.append({match.spotifyId, match.url, match.imageUrl, match.name});
    }
  }
  for (const ArtistResult &result : results) {
    if (matchedIds.contains(result.spotifyId)) {
      annotated.append(result);
    }
  }
  for (const ArtistResult &result : results) {
    if (!matchedIds.contains(result.spotifyId)) {
      annotated.append(result);
    }
  }
  return annotated;
}

void setArtistRowAvatar(QListWidget *list, int role, const QString &key, const QPixmap &pixmap) {
  if (!list || key.isEmpty() || pixmap.isNull()) {
    return;
  }
  for (int row = 0; row < list->count(); ++row) {
    QListWidgetItem *item = list->item(row);
    if (item->data(role).toString().compare(key, Qt::CaseInsensitive) == 0) {
      if (auto *rowWidget = dynamic_cast<ArtistPickerRow *>(list->itemWidget(item))) {
        rowWidget->setAvatar(pixmap);
      }
    }
  }
}

} // namespace

std::optional<SpotifyArtistLink> spotifyArtistLinkFromUrl(const QString &text) {
  static const QRegularExpression pattern(
      QStringLiteral(R"(^\s*(?:https?://)?(?:www\.)?open\.spotify\.com/)"
                     R"((?:intl-[^/]+/)?artist/([A-Za-z0-9]{22})(?:[/?#]\S*)?\s*$)"),
      QRegularExpression::CaseInsensitiveOption);
  const QRegularExpressionMatch match = pattern.match(text);
  if (!match.hasMatch()) {
    return std::nullopt;
  }

  const QString spotifyId = match.captured(1);
  return SpotifyArtistLink{
      spotifyId, QStringLiteral("Unknown artist"),
      QStringLiteral("https://open.spotify.com/artist/") + spotifyId, QString()};
}

QList<SpotifyArtistLink> parseOmkarArtistResults(const QByteArray &payload) {
  static const QRegularExpression spotifyIdPattern(QStringLiteral("^[A-Za-z0-9]{22}$"));
  QList<SpotifyArtistLink> results;
  QSet<QString> seen;
  const QJsonArray artists = QJsonDocument::fromJson(payload)
                                 .object()
                                 .value(QStringLiteral("results"))
                                 .toArray();
  for (const auto &value : artists) {
    const QJsonObject artist = value.toObject();
    const QString id = artist.value(QStringLiteral("id")).toString().trimmed();
    const QString name = artist.value(QStringLiteral("name")).toString().trimmed();
    if (artist.value(QStringLiteral("type")).toString() != QLatin1String("artist") ||
        !spotifyIdPattern.match(id).hasMatch() || name.isEmpty() || seen.contains(id)) {
      continue;
    }

    QUrl profileUrl(artist.value(QStringLiteral("link")).toString());
    if (profileUrl.scheme() != QLatin1String("https") ||
        profileUrl.host() != QLatin1String("open.spotify.com") ||
        !profileUrl.path().startsWith(QStringLiteral("/artist/"))) {
      profileUrl = QUrl(QStringLiteral("https://open.spotify.com/artist/") + id);
    }

    QString imageUrl;
    int largestArea = 0;
    for (const auto &imageValue : artist.value(QStringLiteral("images")).toArray()) {
      const QJsonObject image = imageValue.toObject();
      const QString candidate = image.value(QStringLiteral("link")).toString();
      const int area = image.value(QStringLiteral("width")).toInt() *
                       image.value(QStringLiteral("height")).toInt();
      if (candidate.startsWith(QStringLiteral("https://")) &&
          (imageUrl.isEmpty() || area > largestArea)) {
        imageUrl = candidate;
        largestArea = area;
      }
    }

    seen.insert(id);
    results.append({id, name, profileUrl.toString(), imageUrl});
  }
  return results;
}

CoverSearchDialog::CoverSearchDialog(const QString &artist, const QString &title,
                                     bool canRemoveAlbumArt, QWidget *parent)
    : QDialog(parent), m_previewCache(QString(), this),
      m_canRemoveAlbumArt(canRemoveAlbumArt) {
  m_previewCache.setMaxImageWidth(120);
  CommonUi::PendingNetworkTracker::instance().registerManager(&m_nam);
  m_spotify = new SpotifyCoverSearch(&m_nam, this);
  setupUi();

  m_previewCache.setImageLoadedHandler([this](const QString &thumbUrl, const QPixmap &pixmap) {
    // NetworkImageCache reports the normalized key, which lower-cases the
    // URL; the picker compares keys case-insensitively.
    if (m_picker) {
      m_picker->applyThumbnail(thumbUrl, pixmap);
    }
  });

  m_artistEdit->setText(artist);
  {
    const QSignalBlocker blocker(m_titleEdit);
    m_titleEdit->setText(title);
  }

  if (!artist.trimmed().isEmpty() || !title.trimmed().isEmpty()) {
    startSearch();
  }
}

std::optional<SpotifyArtistLink> selectSpotifyArtist(const QString &artistName,
                                                     const QString &songTitle,
                                                     QWidget *parent) {
  QNetworkAccessManager network;
  CommonUi::PendingNetworkTracker::instance().registerManager(&network);
  SpotifyCoverSearch spotify(&network);
  SpotifyCoverSearch artistMatcher(&network);
  CommonUi::NetworkImageCache avatarCache{QString()};
  avatarCache.setCacheDirectory(spotifyArtistImagesDir());
  // Keep enough detail for hover previews; the table stores a separate 128px copy.
  avatarCache.setMaxImageWidth(kSpotifyArtistImageMaxPx);
  avatarCache.setThumbnailGeneration(false);

  using ArtistResult = SpotifyCoverSearch::ArtistResult;
  using ArtistMatchResult = SpotifyCoverSearch::ArtistMatchResult;
  using ArtistPicker = CommonUi::AsyncSearchPickerWidget<ArtistResult>;

  struct ArtistMatchState {
    QList<ArtistMatchResult> matches;
    QList<ArtistResult> latestResults;
    std::function<void(QList<ArtistResult>, QString)> done;
    quint64 queryId = 0;
  };
  auto matchState = std::make_shared<ArtistMatchState>();
  QPointer<ArtistPicker> picker;
  QHash<QString, QList<ArtistResult>> fallbackResults;
  std::function<void()> activateSelected;

  CommonUi::AsyncSearchPickerDialog<ArtistResult> dialog(
      QStringLiteral("Link Artist to Spotify"),
      [&spotify, &network, &fallbackResults, matchState,
       picker](const QString &query,
               std::function<void(QList<ArtistResult>, QString)> done) {
        const quint64 queryId = ++matchState->queryId;
        matchState->done = std::move(done);
        matchState->latestResults.clear();

        const auto deliver = [matchState, queryId,
                              picker](QList<ArtistResult> results, const QString &error) {
          if (queryId != matchState->queryId) {
            return;
          }
          matchState->latestResults = results;
          if (!matchState->done) {
            return;
          }
          if (picker && picker->currentItem()) {
            picker->setPreferredKey(picker->selectedKey());
          }
          matchState->done(annotateArtistResults(results, matchState->matches), error);
        };

        const std::optional<SpotifyArtistLink> pasted =
            spotifyArtistLinkFromUrl(query);
        if (pasted) {
          // The pasted profile bypasses the search: the row is built from the
          // URL itself. Clearing the old selection keeps the row selected after
          // the results replace the previous query's list.
          if (picker) {
            picker->setCurrentRow(-1);
            picker->setPreferredKey(pasted->spotifyId);
          }
          deliver({ArtistResult{pasted->spotifyId, pasted->url, pasted->imageUrl,
                                pasted->name}},
                  QString());
          return;
        }

        spotify.searchArtists(
            query, 20,
            [&network, &fallbackResults, query, deliver, queryId,
             matchState](QList<ArtistResult> results, const QString &error) mutable {
              if (queryId != matchState->queryId) {
                return;
              }
              if (!results.isEmpty()) {
                deliver(std::move(results), QString());
                return;
              }

              const QString cacheKey = query.trimmed().toCaseFolded();
              if (fallbackResults.contains(cacheKey)) {
                deliver(fallbackResults.value(cacheKey), QString());
                return;
              }
              const QByteArray apiKey = qgetenv("OMKAR_CLOUD_API_KEY").trimmed();
              if (apiKey.isEmpty()) {
                const QString suffix = QStringLiteral(
                    " Set OMKAR_CLOUD_API_KEY to enable Omkar Cloud fallback.");
                deliver({}, error + suffix);
                return;
              }

              QUrl url(QStringLiteral("https://spotify-scraper.omkar.cloud/search/artists"));
              QUrlQuery queryString;
              queryString.addQueryItem(QStringLiteral("query"), query);
              url.setQuery(queryString);
              QNetworkRequest request(url);
              request.setRawHeader("API-Key", apiKey);
              request.setHeader(QNetworkRequest::UserAgentHeader,
                                QStringLiteral("musicplayer/1.0"));
              request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                                   QNetworkRequest::NoLessSafeRedirectPolicy);
              request.setTransferTimeout(15000);
              QNetworkReply *reply = network.get(request);
              QObject::connect(
                  reply, &QNetworkReply::finished, &network,
                  [reply, query, cacheKey, &fallbackResults, deliver, queryId,
                   matchState]() mutable {
                    reply->deleteLater();
                    if (queryId != matchState->queryId) {
                      return;
                    }
                    if (reply->error() != QNetworkReply::NoError) {
                      deliver({}, QStringLiteral("Omkar Cloud artist search failed: %1")
                                      .arg(reply->errorString()));
                      return;
                    }
                    QList<ArtistResult> matches;
                    for (const SpotifyArtistLink &artist :
                         parseOmkarArtistResults(reply->readAll())) {
                      matches.append(
                          {artist.spotifyId, artist.url, artist.imageUrl, artist.name});
                    }
                    fallbackResults.insert(cacheKey, matches);
                    deliver(std::move(matches), QString());
                  });
            });
      },
      parent);

  picker = dialog.picker();
  picker->setSearchPlaceholder(QStringLiteral("Search Spotify artists..."));
  picker->setListIconSize(QSize(48, 48));
  picker->setBusyText(QStringLiteral("Searching Spotify..."));
  picker->setDebounceInterval(500);
  picker->setEmptyText(QStringLiteral("No artists found."));
  picker->setItemRenderer(
      [matchState, songTitle, &activateSelected](QListWidgetItem *item,
                                                             const ArtistResult &result) {
        item->setText(QString());
        item->setToolTip(result.url);
        if (!result.imageUrl.isEmpty()) {
          item->setData(kArtistImageKeyRole,
                        spotifyArtistImageCacheKey(result.imageUrl));
        }

        QString matchedTrack;
        for (const ArtistMatchResult &match : matchState->matches) {
          if (match.spotifyId == result.spotifyId) {
            matchedTrack = match.trackLabel.isEmpty()
                               ? QStringLiteral("%1 - %2").arg(match.name, songTitle)
                               : match.trackLabel;
            break;
          }
        }
        const QString matchText = matchedTrack.isEmpty()
                                      ? QString()
                                      : QStringLiteral("Matches song: %1").arg(matchedTrack);
        auto *row = new ArtistPickerRow(
            item->listWidget(), item, result.name, matchText, result.url,
            [&activateSelected]() {
              if (activateSelected) {
                activateSelected();
              }
            });
        // The row asks for at least its avatar plus the inset, so a themed or
        // larger avatar can never be clipped by the item rectangle. The width
        // stays 0: a negative one makes the size invalid, and Qt then ignores
        // the hint and collapses the row over the artwork.
        item->setSizeHint(
            QSize(0, qMax(kArtistRowMinHeight, qMax(row->minimumSizeHint().height(),
                                                  row->sizeHint().height()))));
        item->listWidget()->setItemWidget(item, row);
      });
  picker->setKeyExtractor([](const ArtistResult &result) { return result.spotifyId; });
  picker->setThumbnailRequest(
      [picker, &avatarCache](const ArtistResult &result, const QString &) {
        if (result.imageUrl.isEmpty()) {
          return;
        }
        const QString cacheKey = spotifyArtistImageCacheKey(result.imageUrl);
        const QPixmap cached = avatarCache.cached(cacheKey);
        if (cached.isNull()) {
          avatarCache.requestTransient(QUrl(result.imageUrl), cacheKey);
        } else if (picker) {
          setArtistRowAvatar(picker->resultList(), kArtistImageKeyRole, cacheKey, cached);
        }
      });
  avatarCache.setImageLoadedHandler([picker](const QString &cacheKey, const QPixmap &pixmap) {
    if (picker) {
      setArtistRowAvatar(picker->resultList(), kArtistImageKeyRole, cacheKey, pixmap);
    }
  });
  dialog.acceptButton()->setText(QStringLiteral("Link Artist"));
  activateSelected = [&dialog]() {
    if (dialog.selectedItem()) {
      dialog.accept();
    }
  };

  if (!songTitle.trimmed().isEmpty()) {
    artistMatcher.matchArtistsWithTrack(
        artistName, songTitle,
        [matchState, picker](QList<ArtistMatchResult> matches, const QString &) {
          matchState->matches = std::move(matches);
          if (!matchState->done || matchState->latestResults.isEmpty()) {
            return;
          }
          if (picker && picker->currentItem()) {
            picker->setPreferredKey(picker->selectedKey());
          }
          matchState->done(
              annotateArtistResults(matchState->latestResults, matchState->matches),
              QString());
        });
  }

  picker->searchEdit()->setText(artistName);
  picker->searchNow();

  if (dialog.exec() != QDialog::Accepted) {
    return std::nullopt;
  }
  const std::optional<ArtistResult> selected = dialog.selectedItem();
  if (!selected) {
    return std::nullopt;
  }
  if (!selected->imageUrl.isEmpty()) {
    const QString imageKey = spotifyArtistImageCacheKey(selected->imageUrl);
    avatarCache.promoteToPermanent(imageKey);
    const QString diskPath = avatarCache.resolveDiskPath(imageKey, false);
    const QString mogrify = QStandardPaths::findExecutable(QStringLiteral("mogrify"));
    if (!diskPath.isEmpty() && QFile::exists(diskPath)) {
      QImage image = CommonUi::ImageUtils::centerCropSquare(
          QImage(diskPath), kSpotifyArtistImageMaxPx);
      if (!image.isNull()) {
        image.save(diskPath, "JPG", 85);
        const QImage avatar = artistAvatarThumbnail(image);
        const QString thumbnailsDir = spotifyArtistThumbnailsDir();
        if (!avatar.isNull() && QDir().mkpath(thumbnailsDir)) {
          const QString avatarPath = thumbnailsDir + QStringLiteral("/") + imageKey +
              QStringLiteral(".jpg");
          avatar.save(avatarPath, "JPG", 85);

          if (!mogrify.isEmpty()) {
            // Both representations are ready before the table starts reading them.
            for (const auto &[path, sidePx] : {
                     std::pair<QString, int>{diskPath, kSpotifyArtistImageMaxPx},
                     std::pair<QString, int>{avatarPath, kSpotifyArtistAvatarPx}}) {
              QStringList args = artistImageResizeArgs(sidePx);
              args.append(path);
              QProcess::execute(mogrify, args);
            }
          }
        }
      }
    }
  }
  return SpotifyArtistLink{selected->spotifyId, selected->name, selected->url,
                           selected->imageUrl};
}
