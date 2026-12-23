#include "settings_dialog.h"

#include <common-qt/audio_engine.h>
using CommonUi::PlaybackOptions;
using CommonUi::PlaybackState;
using CommonUi::StartMode;

#include "../models/track_item.h"

#include <common-qt/design_tokens.h>
#include <common-qt/icons.h>
#include <common-qt/small_button.h>
#include <common-qt/table_action_column.h>
#include <common-qt/table_widget.h>
#include <common-qt/theme.h>
#include <common-qt/waveform_bar.h>

#include <QAbstractItemView>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QSize>
#include <QSizePolicy>
#include <QStringList>
#include <QStyle>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace {

constexpr int kArtworkColumn = 0;
constexpr int kArtistColumn = 1;
constexpr int kSongsColumn = 2;
constexpr int kActionColumn = 3;
constexpr int kMaxArtistSongs = 3;
constexpr int kArtworkSize = 40;
constexpr int kFollowButtonMinHeight = 16;

int tableActionButtonHeight() {
  return std::max(CommonUi::scalePx(CommonUi::DesignTokens::Table::ActionButtonMinHeight),
                  CommonUi::smallControlHeight() -
                      CommonUi::scalePx(CommonUi::DesignTokens::Table::ActionButtonInsetY));
}

QPushButton *followButtonForRow(CommonUi::TableWidget *table, int row) {
  if (!table) {
    return nullptr;
  }
  QWidget *cell = table->cellWidget(row, kActionColumn);
  return cell ? cell->findChild<QPushButton *>(QStringLiteral("spotifyArtistFollowButton"))
              : nullptr;
}

QWidget *createSongsCell(QWidget *parent, const QList<SpotifyArtistSong> &songs,
                         const std::function<void(const SpotifyArtistSong &)> &play) {
  const int count = std::min<int>(static_cast<int>(songs.size()), kMaxArtistSongs);
  if (count <= 0) {
    return nullptr;
  }

  auto *cell = new QWidget(parent);
  cell->setObjectName(QStringLiteral("spotifyArtistSongsCell"));
  auto *layout = new QVBoxLayout(cell);
  layout->setContentsMargins(CommonUi::scalePx(CommonUi::DesignTokens::Table::CellInsetHorizontal),
                             CommonUi::scalePx(2),
                             CommonUi::scalePx(CommonUi::DesignTokens::Table::CellInsetHorizontal),
                             CommonUi::scalePx(2));
  layout->setSpacing(CommonUi::scalePx(1));

  const int buttonHeight = tableActionButtonHeight();
  for (int index = 0; index < count; ++index) {
    const SpotifyArtistSong &song = songs.at(index);
    auto *rowWidget = new QWidget(cell);
    auto *rowLayout = new QHBoxLayout(rowWidget);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(CommonUi::scalePx(4));

    auto *playButton = new CommonUi::SmallButton(rowWidget);
    playButton->setIcon(CommonUi::Icons::play());
    playButton->setObjectName(QStringLiteral("spotifySongPlayButton"));
    playButton->setProperty("spotifySongFilePath", song.filePath);
    playButton->setProperty("spotifySongTitle", song.title);
    playButton->setFixedHeight(buttonHeight);
    playButton->setCursor(Qt::PointingHandCursor);
    playButton->setToolTip(song.title);
    playButton->setAccessibleName(QStringLiteral("Play %1").arg(song.title));
    QObject::connect(playButton, &QPushButton::clicked, playButton, [play, song]() { play(song); });

    auto *titleLabel = new QLabel(song.title, rowWidget);
    titleLabel->setObjectName(QStringLiteral("spotifySongTitle"));
    titleLabel->setTextFormat(Qt::PlainText);
    titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    titleLabel->setToolTip(song.title);
    CommonUi::setTextStyle(titleLabel,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs});

    rowLayout->addWidget(playButton);
    rowLayout->addWidget(titleLabel, 1);
    layout->addWidget(rowWidget);
  }
  layout->addStretch(1);
  return cell;
}

} // namespace

void SettingsDialog::setupSpotifyTab() {
  auto *spotifyLayout = addTab(QStringLiteral("Spotify"));
  addSectionHeader(spotifyLayout, QStringLiteral("Artist URLs & Images"));

  auto *spotifyBtnRow = new QHBoxLayout();
  auto *autoLinkBtn = new QPushButton(QStringLiteral("Auto-link Missing Artists"), this);
  CommonUi::setStyleVariant(autoLinkBtn, CommonUi::StyleVariant::Success);
  connect(autoLinkBtn, &QPushButton::clicked, this,
          &SettingsDialog::autoIndexSpotifyArtistsRequested);
  spotifyBtnRow->addWidget(autoLinkBtn);

  auto *reindexAllBtn = new QPushButton(QStringLiteral("Reindex All Artists"), this);
  CommonUi::setStyleVariant(reindexAllBtn, CommonUi::StyleVariant::Accent);
  connect(reindexAllBtn, &QPushButton::clicked, this,
          &SettingsDialog::reindexSpotifyArtistsRequested);
  spotifyBtnRow->addWidget(reindexAllBtn);
  spotifyBtnRow->addStretch(1);
  spotifyLayout->addLayout(spotifyBtnRow);

  addSectionHeader(spotifyLayout, QStringLiteral("Artist Follow Status"));
  m_spotifyArtistsTable = new CommonUi::TableWidget(this);
  m_spotifyArtistsTable->setObjectName(QStringLiteral("spotifyArtistsTable"));
  m_spotifyArtistsTable->setColumnCount(4);
  m_spotifyArtistsTable->setHorizontalHeaderLabels(
      {QStringLiteral("Artwork"), QStringLiteral("Artist"), QStringLiteral("Songs"),
       QStringLiteral("Action")});
  m_spotifyArtistsTable->setSelectionMode(QAbstractItemView::NoSelection);
  m_spotifyArtistsTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_spotifyArtistsTable->verticalHeader()->setVisible(false);
  auto *header = m_spotifyArtistsTable->horizontalHeader();
  header->setSectionResizeMode(kArtworkColumn, QHeaderView::Fixed);
  header->setSectionResizeMode(kArtistColumn, QHeaderView::Stretch);
  header->setSectionResizeMode(kSongsColumn, QHeaderView::Stretch);
  CommonUi::configureTableActionColumn(m_spotifyArtistsTable, kActionColumn);
  header->setSectionResizeMode(kActionColumn, QHeaderView::Fixed);
  header->setSortIndicatorShown(true);
  header->setSortIndicator(kArtistColumn, Qt::AscendingOrder);
  m_spotifyArtistsTable->setColumnWidth(kArtworkColumn, 60);
  m_spotifyArtistsTable->setIconSize(QSize(kArtworkSize, kArtworkSize));
  m_spotifyArtistsTable->setMinimumHeight(120);
  spotifyLayout->addWidget(m_spotifyArtistsTable, 1);
  connect(header, &QHeaderView::sectionClicked, this, [this](int section) {
    if (section < 0 || section >= m_spotifyArtistsTable->columnCount()) {
      return;
    }
    if (m_spotifySortColumn == section) {
      m_spotifySortOrder = m_spotifySortOrder == Qt::AscendingOrder ? Qt::DescendingOrder
                                                                    : Qt::AscendingOrder;
    } else {
      m_spotifySortColumn = section;
      m_spotifySortOrder = Qt::AscendingOrder;
    }
    m_spotifyArtistsTable->horizontalHeader()->setSortIndicator(m_spotifySortColumn,
                                                                m_spotifySortOrder);
    sortSpotifyArtists();
    populateSpotifyArtistsTable();
  });

  m_spotifyPreviewPlayer = new QWidget(this);
  m_spotifyPreviewPlayer->setObjectName(QStringLiteral("spotifyPreviewPlayer"));
  auto *previewLayout = new QVBoxLayout(m_spotifyPreviewPlayer);
  previewLayout->setContentsMargins(0, CommonUi::scalePx(4), 0, 0);
  previewLayout->setSpacing(CommonUi::scalePx(4));

  auto *previewHeader = new QHBoxLayout();
  previewHeader->setContentsMargins(0, 0, 0, 0);
  previewHeader->setSpacing(CommonUi::scalePx(6));
  m_spotifyPreviewPlayButton = new CommonUi::SmallButton(m_spotifyPreviewPlayer);
  m_spotifyPreviewPlayButton->setObjectName(QStringLiteral("spotifyPreviewPlayPause"));
  m_spotifyPreviewPlayButton->setIcon(CommonUi::Icons::play());
  m_spotifyPreviewPlayButton->setFixedSize(CommonUi::smallControlHeight(),
                                           CommonUi::smallControlHeight());
  m_spotifyPreviewPlayButton->setCursor(Qt::PointingHandCursor);
  connect(m_spotifyPreviewPlayButton, &QPushButton::clicked, this, [this]() {
    if (!m_spotifyPreviewAudio) {
      return;
    }
    if (m_spotifyPreviewAudio->state() == PlaybackState::Playing) {
      m_spotifyPreviewAudio->pause();
    } else {
      m_spotifyPreviewAudio->play();
    }
  });
  m_spotifyPreviewTitle = new QLabel(m_spotifyPreviewPlayer);
  m_spotifyPreviewTitle->setObjectName(QStringLiteral("spotifyPreviewTitle"));
  m_spotifyPreviewTitle->setTextFormat(Qt::PlainText);
  m_spotifyPreviewTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  CommonUi::setTextStyle(
      m_spotifyPreviewTitle,
      {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xs, true});
  m_spotifyPreviewTime = new QLabel(QStringLiteral("0:00 / 0:00"), m_spotifyPreviewPlayer);
  m_spotifyPreviewTime->setObjectName(QStringLiteral("spotifyPreviewTime"));
  CommonUi::setTextStyle(m_spotifyPreviewTime,
                         {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, false,
                          true});
  previewHeader->addWidget(m_spotifyPreviewPlayButton);
  previewHeader->addWidget(m_spotifyPreviewTitle, 1);
  previewHeader->addWidget(m_spotifyPreviewTime);
  previewLayout->addLayout(previewHeader);

  m_spotifyPreviewWaveform = new CommonUi::WaveformBar(m_spotifyPreviewPlayer);
  m_spotifyPreviewWaveform->setObjectName(QStringLiteral("spotifyPreviewWaveform"));
  m_spotifyPreviewWaveform->setRangeSelectionEnabled(false);
  m_spotifyPreviewWaveform->setFixedHeight(CommonUi::scalePx(56));
  connect(m_spotifyPreviewWaveform, &CommonUi::WaveformBar::seekRequested, this,
          [this](qint64 positionMs) {
            if (m_spotifyPreviewAudio) {
              m_spotifyPreviewAudio->seek(positionMs);
            }
          });
  previewLayout->addWidget(m_spotifyPreviewWaveform);
  m_spotifyPreviewPlayer->hide();
  spotifyLayout->addWidget(m_spotifyPreviewPlayer);

  m_spotifyFollowStatusLabel = new QLabel(this);
  m_spotifyFollowStatusLabel->setObjectName(QStringLiteral("spotifyFollowStatus"));
  m_spotifyFollowStatusLabel->setWordWrap(true);
  CommonUi::setTextStyle(m_spotifyFollowStatusLabel,
                         {CommonUi::ColorRole::ErrorText, CommonUi::FontScale::Xs});
  m_spotifyFollowStatusLabel->hide();
  spotifyLayout->addWidget(m_spotifyFollowStatusLabel);
}

void SettingsDialog::setSpotifyArtists(QList<SpotifyArtistSetting> artists,
                                       const QSet<QString> &followedArtistIds,
                                       bool statusLoaded) {
  m_spotifyArtists = std::move(artists);
  m_followedSpotifyArtistIds = followedArtistIds;
  m_spotifyFollowStatusLoaded = statusLoaded;
  m_pendingSpotifyArtistIds.clear();
  m_spotifyFollowErrors.clear();
  sortSpotifyArtists();
  populateSpotifyArtistsTable();
  updateSpotifyFollowStatusLabel(QString());
}

void SettingsDialog::setSpotifyFollowStatus(const QSet<QString> &followedArtistIds,
                                            bool statusLoaded, const QString &error) {
  m_followedSpotifyArtistIds = followedArtistIds;
  m_spotifyFollowStatusLoaded = statusLoaded;
  updateSpotifyFollowStatusLabel(error);
  refreshSpotifyArtistRows();
}

void SettingsDialog::completeSpotifyArtistFollowChange(
    const QString &artistId, bool succeeded, const QString &error,
    const QSet<QString> &followedArtistIds, bool statusLoaded) {
  m_pendingSpotifyArtistIds.remove(artistId);
  if (succeeded) {
    m_spotifyFollowErrors.remove(artistId);
  } else {
    m_spotifyFollowErrors.insert(artistId, error);
  }
  setSpotifyFollowStatus(followedArtistIds, statusLoaded, succeeded ? QString() : error);
}

void SettingsDialog::sortSpotifyArtists() {
  const auto compare = [this](const SpotifyArtistSetting &left,
                              const SpotifyArtistSetting &right) {
    int result = 0;
    switch (m_spotifySortColumn) {
    case kArtworkColumn:
    case kArtistColumn:
      result = QString::compare(left.name, right.name, Qt::CaseInsensitive);
      break;
    case kSongsColumn: {
      const bool leftEmpty = left.songs.isEmpty();
      const bool rightEmpty = right.songs.isEmpty();
      if (leftEmpty != rightEmpty) {
        result = leftEmpty ? 1 : -1;
      } else if (!leftEmpty) {
        result = QString::compare(left.songs.first().title, right.songs.first().title,
                                  Qt::CaseInsensitive);
        if (result == 0) {
          result = left.songs.size() - right.songs.size();
        }
      }
      break;
    }
    case kActionColumn: {
      const bool leftFollowed = m_followedSpotifyArtistIds.contains(left.artistId);
      const bool rightFollowed = m_followedSpotifyArtistIds.contains(right.artistId);
      if (leftFollowed != rightFollowed) {
        result = leftFollowed ? 1 : -1;
      }
      break;
    }
    default:
      break;
    }
    if (result == 0) {
      result = QString::compare(left.name, right.name, Qt::CaseInsensitive);
    }
    if (result == 0) {
      result = QString::compare(left.artistId, right.artistId, Qt::CaseInsensitive);
    }
    return m_spotifySortOrder == Qt::AscendingOrder ? result < 0 : result > 0;
  };
  std::stable_sort(m_spotifyArtists.begin(), m_spotifyArtists.end(), compare);
}

void SettingsDialog::populateSpotifyArtistsTable() {
  m_spotifyArtistsTable->setRowCount(0);
  const int rowCount = static_cast<int>(m_spotifyArtists.size());
  m_spotifyArtistsTable->setRowCount(rowCount);
  const int buttonHeight = tableActionButtonHeight();

  for (int row = 0; row < rowCount; ++row) {
    const SpotifyArtistSetting artist = m_spotifyArtists.at(row);

    auto *artItem = new QTableWidgetItem();
    artItem->setData(Qt::UserRole, artist.artistId);
    artItem->setTextAlignment(Qt::AlignCenter);
    artItem->setToolTip(artist.url);
    if (QFileInfo::exists(artist.imagePath)) {
      const QPixmap art(artist.imagePath);
      if (!art.isNull()) {
        artItem->setIcon(QIcon(art.scaled(kArtworkSize, kArtworkSize, Qt::KeepAspectRatio,
                                          Qt::SmoothTransformation)));
      }
    }
    m_spotifyArtistsTable->setItem(row, kArtworkColumn, artItem);

    auto *nameItem = new QTableWidgetItem(artist.name);
    nameItem->setToolTip(artist.url);
    m_spotifyArtistsTable->setItem(row, kArtistColumn, nameItem);

    QWidget *songsCell = createSongsCell(m_spotifyArtistsTable, artist.songs,
                                         [this](const SpotifyArtistSong &song) {
                                           playSpotifySong(song);
                                         });
    if (songsCell) {
      m_spotifyArtistsTable->setCellWidget(row, kSongsColumn, songsCell);
    }

    const int songCount =
        std::min<int>(static_cast<int>(artist.songs.size()), kMaxArtistSongs);
    const int songsHeight =
        songCount > 0
            ? songCount * (buttonHeight + CommonUi::scalePx(2)) + CommonUi::scalePx(8)
            : 0;
    m_spotifyArtistsTable->setRowHeight(row, std::max(CommonUi::scalePx(56), songsHeight));

    CommonUi::TableCellAction action;
    action.objectName = QStringLiteral("spotifyArtistFollowButton");
    action.enabled = true;
    const QString artistId = artist.artistId;
    const QString artistName = artist.name;
    const QString artistUrl = artist.url;
    action.handler = [this, artistId, artistName, artistUrl]() {
      if (!m_spotifyFollowStatusLoaded || artistId.isEmpty() ||
          m_pendingSpotifyArtistIds.contains(artistId)) {
        return;
      }
      const bool following = !m_followedSpotifyArtistIds.contains(artistId);
      m_spotifyFollowErrors.remove(artistId);
      m_pendingSpotifyArtistIds.insert(artistId);
      updateSpotifyArtistButtons();
      emit spotifyArtistFollowChangeRequested(artistName, artistUrl, following);
    };
    CommonUi::setTableActionCell(m_spotifyArtistsTable, row, kActionColumn, {action},
                                 QStringLiteral("spotifyArtistFollowActionCell"));
  }

  updateSpotifyArtistButtons();
  updateSpotifyActionColumnWidth();
}

void SettingsDialog::refreshSpotifyArtistRows() {
  sortSpotifyArtists();
  bool sameOrder = m_spotifyArtistsTable->rowCount() == m_spotifyArtists.size();
  for (int row = 0; sameOrder && row < m_spotifyArtistsTable->rowCount(); ++row) {
    const QTableWidgetItem *item = m_spotifyArtistsTable->item(row, kArtworkColumn);
    sameOrder = item && item->data(Qt::UserRole).toString() ==
                            m_spotifyArtists.at(row).artistId;
  }
  if (sameOrder) {
    updateSpotifyArtistButtons();
  } else {
    populateSpotifyArtistsTable();
  }
}

void SettingsDialog::updateSpotifyArtistButtons() {
  for (int row = 0; row < m_spotifyArtistsTable->rowCount(); ++row) {
    const QTableWidgetItem *item = m_spotifyArtistsTable->item(row, kArtworkColumn);
    if (!item) {
      continue;
    }
    const QString artistId = item->data(Qt::UserRole).toString();
    auto *button = followButtonForRow(m_spotifyArtistsTable, row);
    if (!button) {
      continue;
    }
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("spotifyArtistId", artistId);

    const bool pending = m_pendingSpotifyArtistIds.contains(artistId);
    if (pending) {
      const bool willFollow = !m_followedSpotifyArtistIds.contains(artistId);
      button->setText(willFollow ? QStringLiteral("Following…")
                                 : QStringLiteral("Unfollowing…"));
      CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Muted);
      button->setEnabled(false);
    } else if (!m_spotifyFollowStatusLoaded || artistId.isEmpty()) {
      button->setText(m_spotifyFollowStatusLoaded ? QStringLiteral("Unavailable")
                                                  : QStringLiteral("Loading…"));
      CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Muted);
      button->setEnabled(false);
    } else if (m_followedSpotifyArtistIds.contains(artistId)) {
      button->setText(QStringLiteral("Unfollow"));
      CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Danger);
      button->setEnabled(true);
    } else {
      button->setText(QStringLiteral("Follow"));
      CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Success);
      button->setEnabled(true);
    }
    button->setToolTip(m_spotifyFollowErrors.value(artistId));
  }
  updateSpotifyActionColumnWidth();
}

void SettingsDialog::updateSpotifyActionColumnWidth() {
  int buttonWidth = 0;
  QFontMetrics metrics = m_spotifyArtistsTable->fontMetrics();
  for (int row = 0; row < m_spotifyArtistsTable->rowCount(); ++row) {
    if (auto *button = followButtonForRow(m_spotifyArtistsTable, row)) {
      button->ensurePolished();
      metrics = button->fontMetrics();
      buttonWidth = std::max(buttonWidth, button->sizeHint().width());
      break;
    }
  }
  const QStringList labels{QStringLiteral("Follow"), QStringLiteral("Unfollow"),
                           QStringLiteral("Following…"), QStringLiteral("Unfollowing…"),
                           QStringLiteral("Loading…"), QStringLiteral("Unavailable")};
  int textWidth = 0;
  for (const QString &label : labels) {
    textWidth = std::max(textWidth, metrics.horizontalAdvance(label));
  }
  const int paddedButtonWidth =
      textWidth +
      2 * CommonUi::scalePx(CommonUi::DesignTokens::Button::PaddingHorizontalCompact);
  buttonWidth = std::max(buttonWidth, paddedButtonWidth);
  if (buttonWidth <= 0) {
    return;
  }
  const int columnWidth =
      buttonWidth +
      2 * CommonUi::scalePx(CommonUi::DesignTokens::Table::CellInsetHorizontal) +
      CommonUi::scalePx(2);
  m_spotifyArtistsTable->setColumnWidth(kActionColumn, columnWidth);
}

void SettingsDialog::updateSpotifyFollowStatusLabel(const QString &error) {
  if (error.isEmpty()) {
    m_spotifyFollowStatusLabel->clear();
    m_spotifyFollowStatusLabel->hide();
    return;
  }
  m_spotifyFollowStatusLabel->setText(error);
  m_spotifyFollowStatusLabel->show();
}

CommonUi::AudioEngine *SettingsDialog::ensureSpotifyPreviewAudio() {
  if (m_spotifyPreviewAudio) {
    return m_spotifyPreviewAudio;
  }
  PlaybackOptions options;
  if (m_machineConfig) {
    options.bufferMs = m_machineConfig->audioBufferMs;
    options.lowCpuPitch = m_machineConfig->lowCpuPitch;
  }
  options.clientName = QStringLiteral("musicplayer-preview");
  m_spotifyPreviewAudio = new CommonUi::AudioEngine(this, options);
  m_spotifyPreviewAudio->setObjectName(QStringLiteral("spotifyPreviewAudio"));
  m_spotifyPreviewAudio->setVolume(m_machineConfig ? m_machineConfig->volume : 100);
  connect(m_spotifyPreviewAudio, &CommonUi::AudioEngine::positionChanged, this,
          [this](qint64 positionMs) {
            m_spotifyPreviewWaveform->setPosition(positionMs);
            updateSpotifyPreviewTime();
          });
  connect(m_spotifyPreviewAudio, &CommonUi::AudioEngine::durationChanged, this,
          [this](qint64 durationMs) {
            if (durationMs > 0) {
              m_spotifyPreviewDurationMs = durationMs;
            }
            m_spotifyPreviewWaveform->setDuration(m_spotifyPreviewDurationMs);
            updateSpotifyPreviewTime();
          });
  connect(m_spotifyPreviewAudio, &CommonUi::AudioEngine::stateChanged, this,
          [this](PlaybackState) { updateSpotifyPreviewControls(); });
  connect(m_spotifyPreviewAudio, &CommonUi::AudioEngine::trackFinished, this, [this]() {
    if (!m_spotifyPreviewAudio) {
      return;
    }
    m_spotifyPreviewAudio->stop();
    m_spotifyPreviewWaveform->setPosition(0);
    updateSpotifyPreviewTime();
    updateSpotifyPreviewControls();
  });
  return m_spotifyPreviewAudio;
}

void SettingsDialog::playSpotifySong(const SpotifyArtistSong &song) {
  if (song.filePath.isEmpty()) {
    return;
  }
  emit spotifyPreviewStarted();
  auto *audio = ensureSpotifyPreviewAudio();
  m_spotifyPreviewDurationMs = 0;
  m_spotifyPreviewTitle->setText(song.title);
  m_spotifyPreviewTitle->setToolTip(song.title);
  m_spotifyPreviewWaveform->setDuration(0);
  m_spotifyPreviewWaveform->setPosition(0);
  m_spotifyPreviewWaveform->setAudioFile(song.filePath);
  m_spotifyPreviewPlayer->show();
  if (!audio->loadFile(song.filePath, StartMode::Play)) {
    return;
  }
  updateSpotifyPreviewTime();
  updateSpotifyPreviewControls();
}

void SettingsDialog::updateSpotifyPreviewControls() {
  const bool playing =
      m_spotifyPreviewAudio && m_spotifyPreviewAudio->state() == PlaybackState::Playing;
  m_spotifyPreviewPlayButton->setIcon(
      playing ? CommonUi::Icons::themeIcon({QStringLiteral("media-playback-pause")},
                                           QStyle::SP_MediaPause)
              : CommonUi::Icons::play());
}

void SettingsDialog::updateSpotifyPreviewTime() {
  const qint64 positionMs =
      m_spotifyPreviewAudio ? m_spotifyPreviewAudio->positionMs() : 0;
  const qint64 durationMs =
      m_spotifyPreviewDurationMs > 0
          ? m_spotifyPreviewDurationMs
          : (m_spotifyPreviewAudio ? m_spotifyPreviewAudio->durationMs() : 0);
  m_spotifyPreviewTime->setText(QStringLiteral("%1 / %2").arg(TrackItem::formatDuration(positionMs),
                                                             TrackItem::formatDuration(durationMs)));
}
