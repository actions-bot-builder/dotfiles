#pragma once

#include <common-qt/network_image_cache.h>
#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>
#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;
class SpotifyCoverSearch;
class QWidget;

struct SpotifyArtistLink {
  QString spotifyId;
  QString name;
  QString url;
  QString imageUrl;
};

/// Searches Spotify's public artist catalogue and returns the chosen profile.
/// When `songTitle` is set, artists credited on a matching track are brought to
/// the top of the results and labelled with the local song.
std::optional<SpotifyArtistLink> selectSpotifyArtist(const QString &artistName,
                                                     const QString &songTitle,
                                                     QWidget *parent = nullptr);
/// Recognizes a pasted Spotify artist profile URL. The returned link keeps that
/// profile and names it "Unknown artist", so the picker can offer it without a
/// search hit.
std::optional<SpotifyArtistLink> spotifyArtistLinkFromUrl(const QString &text);
QList<SpotifyArtistLink> parseOmkarArtistResults(const QByteArray &payload);

namespace CommonUi {
template <typename T> class AsyncSearchPickerWidget;
}

/// One cover hit: the preview the list shows and the full-size cover the dialog
/// downloads on accept.
struct CoverSearchResult {
  QString key;
  QString thumbnailUrl;
  QString fullSizeUrl;
  QString label;
  QString tooltip;
};

/// Searches Spotify and the iTunes catalogue for album art and returns the raw
/// bytes of the selected cover. Both fields are editable and every edit
/// refetches after a short debounce, so imperfect title/artist tags can be
/// corrected in place.
class CoverSearchDialog : public QDialog {
  Q_OBJECT

public:
  explicit CoverSearchDialog(const QString &artist, const QString &title, bool canRemoveAlbumArt,
                             QWidget *parent = nullptr);

  /// Raw bytes of the chosen cover, or empty when album art should be removed.
  QByteArray selectedCoverData() const { return m_selectedImageData; }
  bool removingAlbumArt() const { return m_removeRequested; }

  /// Rewrites an Apple artwork URL to one asking for `sidePx` pixels per side.
  /// The CDN scales on demand; preserving the original quality suffix and
  /// extension avoids forcing a PNG cover to be served as a JPEG.
  static QString makeFullSizeUrl(const QString &url, int sidePx = 700);

protected:
  void reject() override;

private:
  void setupUi();
  void startSearch();
  void searchItunes(const QString &term,
                    std::function<void(QList<CoverSearchResult>, QString)> done);
  void onApplyClicked();
  void loadRecentClipboardImage();
  void decodeNextClipboardImage();
  void useClipboardImage();
  void downloadCover(const QString &fullResUrl);
  QString searchTerm() const;
  void cancelReply(QNetworkReply *&reply);

  QLineEdit *m_artistEdit = nullptr;
  QLineEdit *m_titleEdit = nullptr;
  CommonUi::AsyncSearchPickerWidget<CoverSearchResult> *m_picker = nullptr;
  QLabel *m_statusLabel = nullptr;
  QPushButton *m_applyBtn = nullptr;
  QPushButton *m_removeBtn = nullptr;
  QWidget *m_clipboardChoice = nullptr;

  QNetworkAccessManager m_nam;
  SpotifyCoverSearch *m_spotify = nullptr;
  QNetworkReply *m_searchReply = nullptr;
  QNetworkReply *m_downloadReply = nullptr;
  CommonUi::NetworkImageCache m_previewCache;
  QByteArray m_selectedImageData;
  QStringList m_clipboardImageIds;
  qsizetype m_clipboardImageIndex = 0;
  bool m_canRemoveAlbumArt = false;
  bool m_removeRequested = false;
  quint64 m_searchGeneration = 0;
};
