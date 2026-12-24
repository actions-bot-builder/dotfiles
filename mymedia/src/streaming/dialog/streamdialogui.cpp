#include "streaming/dialog/streamdialog.h"
#include "streaming/streamcontroller.h"

#include <common-qt/prelude.h>
#include <common-qt/ui.h>
#include "media/media_prelude.h"
#include "media/playback/playbackresolver.h"
#include "streaming/core/torrentstreamclient.h"

#include <common-qt/json_store.h>
#include <common-qt/widgets.h>

#include <QLayout>
#include <QSizePolicy>
#include <QStandardItem>


#include "streaming/dialog/streamdialoginternal.h"

using namespace streamdialog_detail;

void StreamDialog::buildUi() {
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(12, 12, 12, 12);
  outer->setSpacing(8);

  m_heading = new QLabel(QStringLiteral("Stream a torrent"), this);
  QFont headingFont = m_heading->font();
  headingFont.setBold(true);
  headingFont.setPointSizeF(headingFont.pointSizeF() + 2.0);
  m_heading->setFont(headingFont);
  m_heading->setWordWrap(true);
  outer->addWidget(m_heading);

  m_hint = new QLabel(
      QStringLiteral("Every season and movie shows its saved release and the episode you were at. "
                     "watchlistd loads the remembered releases as this window opens; nothing "
                     "plays until you press Play."),
      this);
  CommonUi::setStyleVariant(m_hint, CommonUi::StyleVariant::Muted);
  m_hint->setWordWrap(true);
  outer->addWidget(m_hint);

  auto *recentRow = new QHBoxLayout();
  auto *recentLabel = new QLabel(QStringLiteral("Remembered:"), this);
  recentRow->addWidget(recentLabel);
  m_recentCombo = new QComboBox(this);
  m_recentCombo->setObjectName(QStringLiteral("torrentStreamRecent"));
  m_recentCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
  m_recentCombo->setMinimumContentsLength(36);
  recentRow->addWidget(m_recentCombo, 1);
  m_forgetButton = new QPushButton(QStringLiteral("Forget"), this);
  m_forgetButton->setObjectName(QStringLiteral("torrentStreamForget"));
  m_forgetButton->setToolTip(QStringLiteral("Remove the selected magnet from the torrent history"));
  recentRow->addWidget(m_forgetButton);
  outer->addLayout(recentRow);

  auto *inputRow = new QHBoxLayout();
  m_linkEdit = new QLineEdit(this);
  m_linkEdit->setObjectName(QStringLiteral("torrentStreamLink"));
  m_linkEdit->setPlaceholderText(
      QStringLiteral("magnet:?xt=urn:btih:… or a 40-character infohash or a .torrent file"));
  m_linkEdit->setClearButtonEnabled(true);
  inputRow->addWidget(m_linkEdit, 1);
  m_browseButton = new QPushButton(QStringLiteral("Choose .torrent…"), this);
  m_browseButton->setObjectName(QStringLiteral("torrentStreamBrowse"));
  inputRow->addWidget(m_browseButton);
  m_playButton = new QPushButton(QStringLiteral("Play"), this);
  m_playButton->setObjectName(QStringLiteral("torrentStreamPlay"));
  m_playButton->setDefault(true);
  CommonUi::setStyleVariant(m_playButton, CommonUi::StyleVariant::Accent);
  inputRow->addWidget(m_playButton);
  outer->addLayout(inputRow);

  auto *searchRow = new QHBoxLayout();
  m_searchEdit = new QLineEdit(this);
  m_searchEdit->setObjectName(QStringLiteral("torrentStreamSearch"));
  m_searchEdit->setPlaceholderText(
      QStringLiteral("Search The Pirate Bay, Nyaa, Jackett and Rutor…"));
  m_searchEdit->setClearButtonEnabled(true);
  m_searchHistoryCompleter = new CommonUi::HistoryCompleter(this);
  m_searchHistoryCompleter->attachTo(m_searchEdit);
  m_searchHistoryCompleter->setEntries(m_controller ? m_controller->searchHistory() : QStringList());
  searchRow->addWidget(m_searchEdit, 1);
  m_searchButton = new QPushButton(QStringLiteral("Search"), this);
  m_searchButton->setObjectName(QStringLiteral("torrentStreamSearchButton"));
  searchRow->addWidget(m_searchButton);
  outer->addLayout(searchRow);

  m_searchResults = new QTreeWidget(this);
  m_searchResults->setObjectName(QStringLiteral("torrentStreamSearchResults"));
  m_searchResults->setColumnCount(4);
  m_searchResults->setHeaderLabels({QStringLiteral("Release"), QStringLiteral("Size"),
                                    QStringLiteral("Seeds"), QStringLiteral("Engine")});
  m_searchResults->setRootIsDecorated(false);
  m_searchResults->setUniformRowHeights(true);
  m_searchResults->setAlternatingRowColors(true);
  m_searchResults->setSelectionMode(QAbstractItemView::SingleSelection);
  m_searchResults->setEditTriggers(QAbstractItemView::NoEditTriggers);
  // Release takes every spare pixel; the numeric columns keep their content
  // width. The last section must not stretch instead, or Engine would.
  m_searchResults->header()->setStretchLastSection(false);
  m_searchResults->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_searchResults->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_searchResults->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  m_searchResults->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_searchResults->setSortingEnabled(false);
  m_searchResults->setMaximumHeight(220);
  m_searchResults->setToolTip(QStringLiteral("Double-click a release to load its files"));
  m_searchResults->hide();
  outer->addWidget(m_searchResults);

  m_statusLabel = new QLabel(QStringLiteral("Ready."), this);
  m_statusLabel->setObjectName(QStringLiteral("torrentStreamStatus"));
  m_statusLabel->setWordWrap(true);
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Muted);
  outer->addWidget(m_statusLabel);

  m_splitter = new QSplitter(Qt::Horizontal, this);
  m_splitter->setObjectName(QStringLiteral("torrentStreamSplitter"));

  auto *targetsContainer = new QWidget(m_splitter);
  auto *targetsLayout = new QVBoxLayout(targetsContainer);
  targetsLayout->setContentsMargins(0, 0, 6, 0);
  targetsLayout->setSpacing(4);
  auto *targetsHeader = new QLabel(QStringLiteral("Seasons & movies"), targetsContainer);
  CommonUi::setStyleVariant(targetsHeader, CommonUi::StyleVariant::Section);
  targetsLayout->addWidget(targetsHeader);
  m_targetTree = new QTreeWidget(targetsContainer);
  m_targetTree->setObjectName(QStringLiteral("torrentAssignmentTree"));
  m_targetTree->setColumnCount(1);
  m_targetTree->setHeaderHidden(true);
  m_targetTree->setSelectionMode(QAbstractItemView::SingleSelection);
  m_targetTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_targetTree->setUniformRowHeights(true);
  m_targetTree->setAnimated(false);
  m_targetTree->setAlternatingRowColors(true);
  targetsLayout->addWidget(m_targetTree, 1);
  m_splitter->addWidget(targetsContainer);

  auto *torrentContainer = new QWidget(m_splitter);
  auto *torrentLayout = new QVBoxLayout(torrentContainer);
  torrentLayout->setContentsMargins(6, 0, 0, 0);
  torrentLayout->setSpacing(4);

  m_assignmentHint = new QLabel(QStringLiteral("Select a season or movie"), torrentContainer);
  m_assignmentHint->setObjectName(QStringLiteral("torrentAssignmentHint"));
  m_assignmentHint->setWordWrap(true);
  m_assignmentHint->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  CommonUi::setStyleVariant(m_assignmentHint, CommonUi::StyleVariant::Section);
  torrentLayout->addWidget(m_assignmentHint);

  m_editor = new QWidget(torrentContainer);
  m_editor->setObjectName(QStringLiteral("torrentAssignmentPage"));
  m_editor->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  auto *editorLayout = new QVBoxLayout(m_editor);
  editorLayout->setContentsMargins(0, 0, 0, 0);
  editorLayout->setSpacing(6);

  auto *folderRow = new QHBoxLayout();
  auto *folderLabel = new QLabel(QStringLiteral("Folder:"), m_editor);
  folderLabel->setMinimumWidth(64);
  folderRow->addWidget(folderLabel);
  m_folderCombo = new QComboBox(m_editor);
  m_folderCombo->setObjectName(QStringLiteral("torrentAssignmentFolder"));
  folderRow->addWidget(m_folderCombo, 1);
  editorLayout->addLayout(folderRow);

  m_fileRow = new QWidget(m_editor);
  m_fileRow->setObjectName(QStringLiteral("torrentAssignmentFileRow"));
  auto *fileRowLayout = new QHBoxLayout(m_fileRow);
  fileRowLayout->setContentsMargins(0, 0, 0, 0);
  auto *fileLabel = new QLabel(QStringLiteral("File:"), m_fileRow);
  fileLabel->setMinimumWidth(64);
  fileRowLayout->addWidget(fileLabel);
  m_fileCombo = new QComboBox(m_fileRow);
  m_fileCombo->setObjectName(QStringLiteral("torrentAssignmentFile"));
  fileRowLayout->addWidget(m_fileCombo, 1);
  m_fileRow->hide();
  editorLayout->addWidget(m_fileRow);

  auto *editorButtons = new QHBoxLayout();
  editorButtons->addStretch(1);
  m_assignButton = new QPushButton(QStringLiteral("Assign"), m_editor);
  m_assignButton->setObjectName(QStringLiteral("torrentAssignmentAssign"));
  CommonUi::setStyleVariant(m_assignButton, CommonUi::StyleVariant::Accent);
  editorButtons->addWidget(m_assignButton);
  m_targetPlayButton = new QPushButton(QStringLiteral("Play episode"), m_editor);
  m_targetPlayButton->setObjectName(QStringLiteral("torrentAssignmentPlay"));
  CommonUi::setStyleVariant(m_targetPlayButton, CommonUi::StyleVariant::Accent);
  editorButtons->addWidget(m_targetPlayButton);
  editorLayout->addLayout(editorButtons);

  m_assignmentMessage = new QLabel(m_editor);
  m_assignmentMessage->setObjectName(QStringLiteral("torrentAssignmentStatus"));
  m_assignmentMessage->setWordWrap(true);
  m_assignmentMessage->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
  CommonUi::setStyleVariant(m_assignmentMessage, CommonUi::StyleVariant::Muted);
  editorLayout->addWidget(m_assignmentMessage);
  torrentLayout->addWidget(m_editor);

  // Absorbs the pane's leftover height while no file tree is shown, keeping
  // the editor at its size hint instead of spreading the rows apart.
  m_gapSpacer = new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding);
  torrentLayout->addSpacerItem(m_gapSpacer);

  m_filterEdit = new QLineEdit(torrentContainer);
  m_filterEdit->setObjectName(QStringLiteral("torrentStreamFilter"));
  m_filterEdit->setPlaceholderText(QStringLiteral("Filter files in this release…"));
  m_filterEdit->setClearButtonEnabled(true);
  m_filterEdit->hide();
  torrentLayout->addWidget(m_filterEdit);

  m_files = new MediaTreeView(torrentContainer);
  m_files->setObjectName(QStringLiteral("torrentStreamTree"));
  m_fileModel = new QStandardItemModel(m_files);
  m_fileModel->setColumnCount(2);
  m_files->setModel(m_fileModel);
  m_files->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  m_files->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_files->setSelectionBehavior(QAbstractItemView::SelectRows);
  m_files->setSelectionMode(QAbstractItemView::SingleSelection);
  m_files->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_files->setAlternatingRowColors(true);
  m_files->hide();
  torrentLayout->addWidget(m_files, 1);

  m_splitter->addWidget(torrentContainer);
  m_splitter->setSizes({380, 700});
  outer->addWidget(m_splitter, 1);

  auto *footer = new QHBoxLayout();
  footer->addStretch(1);
  auto *closeButton = new QPushButton(QStringLiteral("Close"), this);
  closeButton->setObjectName(QStringLiteral("torrentStreamClose"));
  footer->addWidget(closeButton);
  outer->addLayout(footer);

  connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
  connect(m_browseButton, &QPushButton::clicked, this, &StreamDialog::chooseTorrentFile);
  connect(m_playButton, &QPushButton::clicked, this, &StreamDialog::playFromInput);
  connect(m_linkEdit, &QLineEdit::returnPressed, this, &StreamDialog::playFromInput);
  connect(m_searchButton, &QPushButton::clicked, this, &StreamDialog::runSearch);
  connect(m_searchEdit, &QLineEdit::returnPressed, this, &StreamDialog::runSearch);
  connect(m_searchResults, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *item, int) { loadSearchResult(item); });
  connect(m_filterEdit, &QLineEdit::textChanged, this, &StreamDialog::applyFileFilter);
  connect(m_files, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
    if (index.data(MediaTreeModel::IsMediaRole).toBool()) {
      playSelectedFile();
    }
  });
  connect(m_targetTree, &QTreeWidget::itemSelectionChanged, this,
          &StreamDialog::onTargetSelectionChanged);
  connect(m_targetTree, &QTreeWidget::itemDoubleClicked, this,
          [this](QTreeWidgetItem *item, int) {
            if (!item) {
              return;
            }
            QTreeWidgetItem *target = item->parent() ? item->parent() : item;
            const QString key = target->data(0, kTargetKeyRole).toString();
            if (key.isEmpty()) {
              return;
            }
            selectTarget(key, true);
            if (!item->parent()) {
              playTarget();
              return;
            }
            playTargetFile(item->data(0, kFileIDRole).toInt(),
                           item->data(0, kFilePathRole).toString(),
                           item->data(0, kFilePositionRole).toDouble());
          });
  connect(m_recentCombo, QOverload<int>::of(&QComboBox::activated), this,
          &StreamDialog::onRecentSourceActivated);
  connect(m_forgetButton, &QPushButton::clicked, this, &StreamDialog::forgetRecentSource);
  connect(m_folderCombo, &QComboBox::currentIndexChanged, this,
          [this](int) { refreshAssignmentFiles(); });
  connect(m_assignButton, &QPushButton::clicked, this, &StreamDialog::toggleAssignment);
  connect(m_targetPlayButton, &QPushButton::clicked, this, &StreamDialog::playTarget);
}

void StreamDialog::setStatus(const QString &text, bool error) {
  m_statusLabel->setText(text);
  CommonUi::setStyleVariant(m_statusLabel, error ? CommonUi::StyleVariant::Danger
                                                : CommonUi::StyleVariant::Muted);
}

void StreamDialog::setAssignmentMessage(const QString &text, bool error) {
  if (!m_assignmentMessage) {
    return;
  }
  m_assignmentMessage->setText(text);
  CommonUi::setStyleVariant(m_assignmentMessage, error ? CommonUi::StyleVariant::Danger
                                                      : CommonUi::StyleVariant::Muted);
}

void StreamDialog::setFileAreaVisible(bool visible) {
  if (m_files) {
    m_files->setVisible(visible);
  }
  if (!m_gapSpacer) {
    return;
  }
  m_gapSpacer->changeSize(0, 0, QSizePolicy::Minimum,
                          visible ? QSizePolicy::Minimum : QSizePolicy::Expanding);
  if (m_editor && m_editor->parentWidget() && m_editor->parentWidget()->layout()) {
    m_editor->parentWidget()->layout()->invalidate();
  }
}

void StreamDialog::setBusy(bool busy) {
  if (m_playButton) {
    m_playButton->setEnabled(!busy);
    m_playButton->setText(busy ? QStringLiteral("Working…") : QStringLiteral("Play"));
  }
  if (m_browseButton) {
    m_browseButton->setEnabled(!busy);
  }
  if (m_linkEdit) {
    m_linkEdit->setReadOnly(busy);
  }
  m_assignmentBusy = busy;
  refreshAssignmentEditor();
}

void StreamDialog::resetFiles() {
  ++m_loadGeneration;
  m_torrentLoadedInServer = false;
  m_hash.clear();
  m_loadedInput.clear();
  m_loadedTitle.clear();
  m_status = QJsonObject();
  m_fileFolderBoundary.clear();
  m_currentEpisodeFileID = 0;
  m_currentEpisodePosition = 0;
  m_fileModel->clear();
  m_fileItems.clear();
  setFileAreaVisible(false);
  m_filterEdit->clear();
  m_filterEdit->hide();
}
QString StreamDialog::statusTitle(const QJsonObject &status) const {
  QString title = status.value(QStringLiteral("title")).toString().trimmed();
  if (title.isEmpty()) {
    title = status.value(QStringLiteral("name")).toString().trimmed();
  }
  if (title.isEmpty()) {
    title = m_title;
  }
  return title;
}

