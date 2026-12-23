#include "cover_search_dialog.h"
#include <common-qt/prelude.h>
#include <common-qt/core.h>
#include <common-qt/ui.h>

#include "config.h"
#include "spotify_cover_search.h"
#include "cover_thumbs.h"


#include <common-qt/widgets.h>
#include <common-qt/image_utils.h>
#include <common-qt/process_runner.h>
#include <common-qt/theme.h>
#include <QBuffer>
#include <QFrame>
#include <QImageReader>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>


namespace {
using Picker = CommonUi::AsyncSearchPickerWidget<CoverSearchResult>;
using DoneHandler = std::function<void(QList<CoverSearchResult>, QString)>;

class RoundedImagePreview : public QWidget {
public:
  explicit RoundedImagePreview(QWidget *parent = nullptr) : QWidget(parent) {
    setFixedSize(80, 80);
    setAttribute(Qt::WA_TransparentForMouseEvents);
  }

  void setImage(QImage image) {
    m_image = std::move(image);
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    const QImage square = CommonUi::ImageUtils::centerCropSquare(m_image, 320);
    CoverThumbs::drawRoundedImage(
        &painter, rect().adjusted(1, 1, -1, -1), square, 8.0, false,
        CommonUi::themeColor(CommonUi::ColorRole::Surface));
  }

private:
  QImage m_image;
};

/// A tall result row with an image preview that applies the recent clipboard image.
class ClipboardImageChoice : public QFrame {
public:
  explicit ClipboardImageChoice(QWidget *parent = nullptr) : QFrame(parent) {
    setObjectName(QStringLiteral("clipboardImageChoice"));
    CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Panel);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName(QStringLiteral("Use clipboard image"));
    setToolTip(QStringLiteral("Use this image as album art"));
    setMinimumHeight(96);
    setMaximumHeight(104);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(12);
    m_preview = new RoundedImagePreview(this);
    auto *label = new QLabel(QStringLiteral("Use clipboard image"), this);
    m_preview->setAttribute(Qt::WA_TransparentForMouseEvents);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(m_preview);
    layout->addWidget(label, 1);
  }

  void setImage(const QImage &image) { m_preview->setImage(image); }
  void setActivatedHandler(std::function<void()> handler) {
    m_activated = std::move(handler);
  }

protected:
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton) {
      m_pressed = true;
      event->accept();
      return;
    }
    QFrame::mousePressEvent(event);
  }

  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && m_pressed) {
      m_pressed = false;
      if (rect().contains(event->position().toPoint()) && m_activated) {
        m_activated();
      }
      event->accept();
      return;
    }
    QFrame::mouseReleaseEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override {
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter ||
         event->key() == Qt::Key_Space) && m_activated) {
      m_activated();
      event->accept();
      return;
    }
    QFrame::keyPressEvent(event);
  }

private:
  RoundedImagePreview *m_preview = nullptr;
  std::function<void()> m_activated;
  bool m_pressed = false;
};

QStringList recentBinaryClipboardIds(const QByteArray &output) {
  QStringList ids;
  const QStringList lines =
      QString::fromUtf8(output).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  const qsizetype count = std::min<qsizetype>(10, lines.size());
  for (qsizetype i = 0; i < count; ++i) {
    const QString &line = lines.at(i);
    const qsizetype separator = line.indexOf(QLatin1Char('\t'));
    if (separator <= 0) {
      continue;
    }
    const QString preview = line.mid(separator + 1);
    if (preview.startsWith(QStringLiteral("[[")) &&
        preview.endsWith(QStringLiteral("]]")) &&
        preview.contains(QStringLiteral("binary data"), Qt::CaseInsensitive)) {
      ids.append(line.left(separator));
    }
  }
  return ids;
}

QImage clipboardPreview(const QByteArray &data) {
  QBuffer buffer;
  buffer.setData(data);
  if (!buffer.open(QIODevice::ReadOnly)) {
    return {};
  }
  QImageReader reader(&buffer);
  if (!reader.canRead()) {
    return {};
  }
  const QSize size = reader.size();
  if (size.isValid()) {
    reader.setScaledSize(size.scaled(QSize(320, 320), Qt::KeepAspectRatio));
  }
  return reader.read();
}

CoverSearchResult toResult(const QJsonObject &object) {
  const QString collection = object.value(QStringLiteral("collectionName")).toString();
  const QString artist = object.value(QStringLiteral("artistName")).toString();
  const QString track = object.value(QStringLiteral("trackName")).toString();
  const QString title = !track.isEmpty() ? track : collection;

  CoverSearchResult result;
  result.key = QStringLiteral("itunes:");
  if (object.value(QStringLiteral("trackId")).isDouble()) {
    result.key += QString::number(
        static_cast<qint64>(object.value(QStringLiteral("trackId")).toDouble()));
  } else {
    result.key += object.value(QStringLiteral("collectionId")).toVariant().toString();
  }
  result.thumbnailUrl = object.value(QStringLiteral("artworkUrl100")).toString();
  result.fullSizeUrl = CoverSearchDialog::makeFullSizeUrl(result.thumbnailUrl, 700);
  result.label = artist.isEmpty() || title.isEmpty()
                     ? (title.isEmpty() ? artist : title)
                     : artist + QStringLiteral(" - ") + title;
  result.tooltip = artist;
  if (!track.isEmpty()) {
    result.tooltip += QStringLiteral(" — ") + track;
  }
  if (!collection.isEmpty()) {
    result.tooltip += QStringLiteral(" (") + collection + QStringLiteral(")");
  }
  result.tooltip += QStringLiteral(" · iTunes");
  return result;
}

QList<CoverSearchResult> parseResults(const QByteArray &payload) {
  QList<CoverSearchResult> results;
  QSet<QString> seen;
    for (const auto &value :
      QJsonDocument::fromJson(payload).object().value(QStringLiteral("results")).toArray()) {
    if (!value.isObject()) {
      continue;
    }
    const CoverSearchResult result = toResult(value.toObject());
    if (result.thumbnailUrl.isEmpty() || seen.contains(result.key)) {
      continue;
    }
    seen.insert(result.key);
    results.append(result);
  }
  return results;
}

} // namespace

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

QString CoverSearchDialog::makeFullSizeUrl(const QString &url, int sidePx) {
  static const QRegularExpression regex(
      QStringLiteral("/\\d+x\\d+([a-zA-Z0-9_-]*\\.[a-zA-Z0-9]+)$"));
  const QRegularExpressionMatch match = regex.match(url);
  if (match.hasMatch()) {
    const QString target = QStringLiteral("/%1x%1%2").arg(sidePx).arg(match.captured(1));
    QString result = url;
    result.replace(regex, target);
    return result;
  }

  static const QRegularExpression fallback(QStringLiteral("100x100bb\\.jpg$"));
  QString result = url;
  result.replace(fallback, QStringLiteral("%1x%1bb.jpg").arg(sidePx));
  return result;
}

void CoverSearchDialog::setupUi() {
  auto *root = CommonUi::initDialog(this, QStringLiteral("Edit Album Art"), 580, 520);

  auto *form = new QFormLayout();
  form->setSpacing(8);

  m_artistEdit = new QLineEdit(this);
  m_artistEdit->setPlaceholderText(QStringLiteral("Artist name..."));
  form->addRow(QStringLiteral("Artist:"), m_artistEdit);

  m_titleEdit = new QLineEdit(this);
  m_titleEdit->setPlaceholderText(QStringLiteral("Track or album title..."));
  form->addRow(QStringLiteral("Track / Album:"), m_titleEdit);
  root->addLayout(form);

  m_picker = new Picker(this);
  m_picker->setListIconSize(QSize(56, 56));
  m_picker->resultList()->setUniformItemSizes(true);
  m_picker->resultList()->setSpacing(2);
  m_picker->setSearchVisible(false);
  m_picker->setDebounceInterval(400);
  m_picker->setBusyText(QStringLiteral("Searching Spotify and iTunes…"));
  m_picker->setEmptyText(QStringLiteral("No album art found. Try tweaking the search."));
  m_picker->setItemRenderer([](QListWidgetItem *item, const CoverSearchResult &result) {
    item->setText(result.label);
    item->setToolTip(result.tooltip);
    // Width 0, not -1: a negative width makes the size invalid, Qt ignores the
    // hint and the 56 px thumbnail no longer fits its row.
    item->setSizeHint(QSize(0, 64));
  });
  m_picker->setKeyExtractor([](const CoverSearchResult &result) { return result.key; });
  m_picker->setThumbnailRequest([this](const CoverSearchResult &result, const QString &key) {
    const QPixmap cached = m_previewCache.cached(key);
    if (cached.isNull()) {
      m_previewCache.requestTransient(QUrl(result.thumbnailUrl), key);
    } else {
      m_picker->applyThumbnail(key, cached);
    }
  });
  m_picker->setQueryHandler(
      [this](const QString &, DoneHandler done) {
        const QString term = searchTerm();
        const quint64 generation = ++m_searchGeneration;
        if (term.isEmpty()) {
          cancelReply(m_searchReply);
          done({}, QStringLiteral("Enter an artist or track/album name to search."));
          return;
        }

        struct SearchState {
          DoneHandler done;
          int pending = 2;
          bool deliveredFirst = false;
          QStringList errors;
          QSet<QString> deliveredKeys;
        };

        auto state = std::make_shared<SearchState>();
        state->done = std::move(done);
        const auto handleSource = [this, state, generation](bool spotify,
                                                            QList<CoverSearchResult> results,
                                                            const QString &error) {
          if (generation != m_searchGeneration) {
            return;
          }
          --state->pending;
          if (!error.isEmpty()) {
            state->errors.append(error);
          }

          QList<CoverSearchResult> unique;
          unique.reserve(results.size());
          for (CoverSearchResult &result : results) {
            if (!state->deliveredKeys.contains(result.key)) {
              state->deliveredKeys.insert(result.key);
              unique.append(std::move(result));
            }
          }

          if (!state->deliveredFirst) {
            if (!unique.isEmpty()) {
              state->deliveredFirst = true;
              state->done(std::move(unique), QString());
              if (state->pending > 0 && m_picker) {
                m_picker->setStatusText(spotify ? QStringLiteral("Searching iTunes…")
                                                : QStringLiteral("Searching Spotify…"));
              }
              return;
            }
            if (state->pending > 0) {
              if (m_picker) {
                m_picker->setStatusText(spotify ? QStringLiteral("Searching iTunes…")
                                                : QStringLiteral("Searching Spotify…"));
              }
              return;
            }
            QString message;
            if (!state->errors.isEmpty()) {
              message = state->errors.join(QLatin1Char(' '));
            }
            state->done({}, message);
            return;
          }

          if (m_picker) {
            m_picker->appendResults(std::move(unique));
            if (state->pending > 0) {
              m_picker->setStatusText(spotify ? QStringLiteral("Searching iTunes…")
                                              : QStringLiteral("Searching Spotify…"));
            }
          }
        };

        m_spotify->search(
            term, 12,
            [handleSource](QList<SpotifyCoverSearch::Result> results, const QString &error) {
              QList<CoverSearchResult> converted;
              converted.reserve(results.size());
              for (const SpotifyCoverSearch::Result &result : results) {
                converted.append(CoverSearchResult{result.key, result.thumbnailUrl,
                                                   result.fullSizeUrl, result.label,
                                                   result.tooltip});
              }
              handleSource(true, std::move(converted), error);
            });
        searchItunes(term, [handleSource](QList<CoverSearchResult> results, const QString &error) {
          handleSource(false, std::move(results), error);
        });
      });
  root->addWidget(m_picker, 1);

  auto *clipboardChoice = new ClipboardImageChoice(this);
  clipboardChoice->hide();
  clipboardChoice->setActivatedHandler([this]() { useClipboardImage(); });
  m_clipboardChoice = clipboardChoice;
  root->addWidget(clipboardChoice);

  m_statusLabel = new QLabel(this);
  CommonUi::setTextStyle(m_statusLabel, CommonUi::TextStyles::Caption);
  m_statusLabel->setWordWrap(true);
  root->addWidget(m_statusLabel);

  auto *bottomRow = new QHBoxLayout();
  m_removeBtn = new QPushButton(QStringLiteral("Remove album art"), this);
  m_removeBtn->setEnabled(m_canRemoveAlbumArt);
  bottomRow->addWidget(m_removeBtn);
  bottomRow->addStretch(1);
  root->addLayout(bottomRow);

  m_applyBtn = CommonUi::addDialogButtons(root, this, QStringLiteral("Set as Album Art"));
  m_applyBtn->setEnabled(false);
  connect(m_applyBtn, &QPushButton::clicked, this, &CoverSearchDialog::onApplyClicked);
  connect(m_removeBtn, &QPushButton::clicked, this, [this]() {
    m_selectedImageData.clear();
    m_removeRequested = true;
    accept();
  });

  m_picker->setSelectionHandler(
      [this](const CoverSearchResult *result) { m_applyBtn->setEnabled(result != nullptr); });
  m_picker->setActivatedHandler([this](const CoverSearchResult *result) {
    if (result) {
      downloadCover(result->fullSizeUrl);
    }
  });

  m_picker->addSearchSource(m_artistEdit);
  connect(m_titleEdit, &QLineEdit::textChanged, m_picker, [this]() { m_picker->queueSearch(); });
  connect(m_titleEdit, &QLineEdit::returnPressed, this, &CoverSearchDialog::startSearch);
  connect(m_artistEdit, &QLineEdit::returnPressed, this, &CoverSearchDialog::startSearch);
  loadRecentClipboardImage();
}

QString CoverSearchDialog::searchTerm() const {
  return (m_artistEdit->text().trimmed() + QLatin1Char(' ') + m_titleEdit->text().trimmed())
      .trimmed();
}

void CoverSearchDialog::startSearch() {
  m_picker->searchNow();
}

void CoverSearchDialog::searchItunes(
    const QString &term, std::function<void(QList<CoverSearchResult>, QString)> done) {
  cancelReply(m_searchReply);
  QUrl url(QStringLiteral("https://itunes.apple.com/search"));
  QUrlQuery query;
  query.addQueryItem(QStringLiteral("term"), term);
  query.addQueryItem(QStringLiteral("entity"), QStringLiteral("song"));
  query.addQueryItem(QStringLiteral("limit"), QStringLiteral("12"));
  url.setQuery(query);

  QNetworkRequest request(url);
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("musicplayer/1.0"));
  m_searchReply = m_nam.get(request);
  QNetworkReply *reply = m_searchReply;
  connect(reply, &QNetworkReply::finished, this, [this, reply, done = std::move(done)]() {
    if (m_searchReply == reply) {
      m_searchReply = nullptr;
    }
    reply->deleteLater();

    if (reply->error() != QNetworkReply::NoError) {
      // A cancelled query was already superseded; the picker drops its result.
      done({}, reply->error() == QNetworkReply::OperationCanceledError
                   ? QString()
                   : QStringLiteral("iTunes search failed: %1").arg(reply->errorString()));
      return;
    }

    const QByteArray payload = reply->readAll();
    if (!QJsonDocument::fromJson(payload).isObject()) {
      done({}, QStringLiteral("Invalid response from iTunes."));
      return;
    }
    done(parseResults(payload), QString());
  });
}

void CoverSearchDialog::cancelReply(QNetworkReply *&reply) {
  if (reply) {
    reply->abort();
    reply->deleteLater();
    reply = nullptr;
  }
}

void CoverSearchDialog::reject() {
  ++m_searchGeneration;
  cancelReply(m_searchReply);
  cancelReply(m_downloadReply);
  QDialog::reject();
}

void CoverSearchDialog::onApplyClicked() {
  if (const CoverSearchResult *selected = m_picker->currentItem()) {
    m_removeRequested = false;
    downloadCover(selected->fullSizeUrl);
  }
}

void CoverSearchDialog::loadRecentClipboardImage() {
  CommonUi::ProcessRunner::runAsync(
      this, QStringLiteral("sh"),
      {QStringLiteral("-c"), QStringLiteral("cliphist list | head -n 10")}, 3000,
      [this](const CommonUi::ProcessResult &result) {
        if (!result.succeeded()) {
          return;
        }
        m_clipboardImageIds = recentBinaryClipboardIds(result.standardOutput);
        m_clipboardImageIndex = 0;
        decodeNextClipboardImage();
      });
}

void CoverSearchDialog::decodeNextClipboardImage() {
  if (m_clipboardImageIndex >= m_clipboardImageIds.size()) {
    return;
  }
  const QString entryId = m_clipboardImageIds.at(m_clipboardImageIndex++);
  CommonUi::ProcessRunner::runAsync(
      this, QStringLiteral("cliphist"), {QStringLiteral("decode"), entryId}, 5000,
      [this](const CommonUi::ProcessResult &result) {
        if (result.succeeded()) {
          QImage preview = clipboardPreview(result.standardOutput);
          if (!preview.isNull()) {
            m_selectedImageData = result.standardOutput;
            m_removeRequested = false;
            auto *choice = static_cast<ClipboardImageChoice *>(m_clipboardChoice);
            choice->setImage(preview);
            choice->show();
            return;
          }
        }
        decodeNextClipboardImage();
      });
}

void CoverSearchDialog::useClipboardImage() {
  if (m_selectedImageData.isEmpty()) {
    return;
  }
  m_removeRequested = false;
  accept();
}

void CoverSearchDialog::downloadCover(const QString &fullResUrl) {
  if (fullResUrl.isEmpty()) {
    return;
  }

  cancelReply(m_downloadReply);
  m_statusLabel->setText(QStringLiteral("Downloading full-size cover art..."));
  m_applyBtn->setEnabled(false);

  QNetworkRequest request{QUrl(fullResUrl)};
  request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("musicplayer/1.0"));
  m_downloadReply = m_nam.get(request);

  connect(m_downloadReply, &QNetworkReply::finished, this, [this]() {
    if (!m_downloadReply) {
      return;
    }
    QNetworkReply *reply = m_downloadReply;
    m_downloadReply = nullptr;
    reply->deleteLater();

    if (reply->error() == QNetworkReply::NoError) {
      m_selectedImageData = reply->readAll();
      m_removeRequested = false;
      accept();
    } else {
      if (reply->error() != QNetworkReply::OperationCanceledError) {
        m_statusLabel->setText(QStringLiteral("Download failed: %1").arg(reply->errorString()));
      }
      m_applyBtn->setEnabled(m_picker->currentItem() != nullptr);
    }
  });
}
