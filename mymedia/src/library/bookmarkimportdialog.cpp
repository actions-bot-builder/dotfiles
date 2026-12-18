#include "library/bookmarkimportdialog.h"
#include <common-qt/ui.h>
#include <common-qt/media.h>
#include "core/models.h"
#include "watchlist/watchlistclient.h"
#include "library/bookmarkservice.h"
#include "library/bookmarkeditdialog.h"
#include "core/styles.h"
#include <common-qt/browser_launcher.h>
#include <common-qt/dialog_helpers.h>

#include <common-qt/widgets.h>
#include <QScrollBar>

#include <algorithm>

namespace {

bool isDeletableSource(const BookmarkSourceIdentity &source) {
  return !source.profileId.isEmpty() && !source.bookmarkId.isEmpty() &&
         !source.bookmarkId.startsWith(QStringLiteral("pending:")) &&
         !source.parentId.isEmpty() && !source.url.isEmpty() && source.dateAdded > 0 &&
         source.unmodifiableKnown && !source.unmodifiable;
}

BookmarkEntry bookmarkEntryForSource(const BookmarkSourceIdentity &source) {
  BookmarkEntry entry;
  entry.profileId = source.profileId;
  entry.id = source.bookmarkId;
  entry.parentId = source.parentId;
  entry.url = source.url;
  entry.title = source.title;
  entry.folderPath = source.folderPath;
  entry.dateAdded = source.dateAdded;
  entry.unmodifiable = source.unmodifiable;
  entry.unmodifiableKnown = source.unmodifiableKnown;
  entry.syncing = source.syncing;
  entry.syncingKnown = source.syncingKnown;
  entry.titleLower = entry.title.toCaseFolded();
  entry.urlLower = entry.url.toCaseFolded();
  entry.folderLower = entry.folderPath.toCaseFolded();
  return entry;
}

} // namespace

BookmarkImportDialog::BookmarkImportDialog(const QString &bookmarksPath,
                                           const QStringList &scanFolders,
                                           const QSet<QString> &existingImdbIds,
                                           const QStringList &availableTags, ImdbApi *imdbApi,
                                           QWidget *parent, Config *config,
                                           QSet<QString> ignoredImdbIds, WatchlistClient *client,
                                           BookmarkService *bookmarkService)
    : QDialog(parent), m_api(imdbApi), m_client(client), m_bookmarkService(bookmarkService),
      m_bookmarksPath(bookmarksPath), m_scanFolders(scanFolders), m_availableTags(availableTags) {
  Q_UNUSED(config);
  m_ignoredImdbIds = std::move(ignoredImdbIds);

  setupUi();
  connect(m_api, &ImdbApi::posterLoaded, this, &BookmarkImportDialog::onPosterLoaded);
  if (m_client) {
    connect(m_client, &WatchlistClient::itemAddCompleted, this,
            &BookmarkImportDialog::onItemAddCompleted);
  }
  if (m_bookmarkService) {
    connect(m_bookmarkService, &BookmarkService::stateChanged, this,
            &BookmarkImportDialog::onBookmarkServiceChanged);
  }
  loadBookmarks(bookmarksPath, scanFolders, existingImdbIds);
}

void BookmarkImportDialog::setupUi() {
  setWindowTitle("Import Titles from Bookmarks");
  resize(1224, 670);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(12, 12, 12, 12);
  rootLayout->setSpacing(8);

  auto *headerLabel = new QLabel("Bookmarks containing IMDb references in scanned folders (select "
                                 "and press Enter / click Import):",
                                 this);
  CommonUi::setStyleVariant(headerLabel, CommonUi::StyleVariant::Header);
  rootLayout->addWidget(headerLabel);

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  m_listWidget = new QListWidget(this);
  m_listWidget->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_listWidget, &QListWidget::customContextMenuRequested, this,
          &BookmarkImportDialog::showContextMenu);
  splitter->addWidget(m_listWidget);
  connect(m_listWidget, &QListWidget::itemSelectionChanged, this,
          &BookmarkImportDialog::onItemSelectionChanged);
  m_listWidget->setEditTriggers(QAbstractItemView::EditKeyPressed);
  CommonUi::commitItemEditorOnOutsideClick(m_listWidget);
  connect(m_listWidget, &QListWidget::itemChanged, this,
          &BookmarkImportDialog::onCandidateItemChanged);
  connect(m_listWidget, &QListWidget::itemDoubleClicked, m_listWidget,
          [this](QListWidgetItem *item) { m_listWidget->editItem(item); });

  auto *detailsPane = new QWidget(this);
  auto *detailsLayout = new QVBoxLayout(detailsPane);
  detailsLayout->setContentsMargins(10, 0, 0, 0);
  detailsLayout->setSpacing(8);

  m_posterPanel = new CommonUi::MediaHeaderPanel(
      CommonUi::MediaHeaderPanel::Layout::PosterBesideSynopsis, detailsPane);
  m_posterPanel->setPosterHeight(266);
  m_posterPanel->setPosterMinimumWidth(120);
  m_posterPanel->setPosterPlaceholder(QStringLiteral("[Loading poster…]"));
  m_synopsisEdit = m_posterPanel->synopsisEdit();
  m_synopsisEdit->setObjectName(QStringLiteral("bookmarkImportSynopsis"));
  connect(m_posterPanel, &CommonUi::MediaHeaderPanel::posterClicked, this, [this]() {
    const int row = m_listWidget->currentRow();
    if (row < 0 || row >= m_candidates.size()) {
      return;
    }
    const QString id = m_candidates[row].id;
    const QPixmap poster = m_api->cachedPoster(id);
    if (!poster.isNull()) {
      CommonUi::PreviewDialog::showPreview(poster, m_api->cacheFilePath(id), this);
    }
  });
  detailsLayout->addWidget(m_posterPanel);

  m_titleEdit = new QLineEdit(detailsPane);
  m_titleEdit->setObjectName("bookmarkImportTitle");
  m_titleEdit->setPlaceholderText("Title to import");
  setTextStyle(m_titleEdit, TextStyles::SectionWide);
  detailsLayout->addWidget(m_titleEdit);
  connect(m_titleEdit, &QLineEdit::textChanged, this, [this](const QString &text) {
    if (m_isRemoving) {
      return;
    }
    const int row = m_listWidget->currentRow();
    const QString title = text.trimmed();
    if (row < 0 || row >= m_candidates.size() || row >= m_listWidget->count() || title.isEmpty()) {
      return;
    }
    m_candidates[row].title = title;
    QListWidgetItem *item = m_listWidget->item(row);
    if (item && item->text() != title) {
      const QSignalBlocker blocker(m_listWidget);
      item->setText(title);
    }
  });

  auto *middleRow = new QHBoxLayout();
  middleRow->setContentsMargins(0, 0, 0, 0);
  middleRow->setSpacing(12);

  auto *optionsCol = new QVBoxLayout();
  optionsCol->setContentsMargins(0, 0, 0, 0);
  optionsCol->setSpacing(4);

  m_folderLabel = new QLabel(detailsPane);
  CommonUi::setStyleVariant(m_folderLabel, CommonUi::StyleVariant::Muted);
  m_folderLabel->setWordWrap(true);
  optionsCol->addWidget(m_folderLabel);

  m_sourceCombo = new QComboBox(detailsPane);
  m_sourceCombo->setObjectName(QStringLiteral("bookmarkImportSource"));
  m_sourceCombo->setToolTip(QStringLiteral("Choose the exact Chrome bookmark instance for "
                                          "delete actions."));
  optionsCol->addWidget(m_sourceCombo);

  m_movieCheck = new QCheckBox("Movie (no season tracking)", detailsPane);
  connect(m_movieCheck, &QCheckBox::toggled, this, [this](bool checked) {
    m_seasonSpin->setEnabled(!checked);
    if (checked)
      m_seasonSpin->setValue(0);
  });
  optionsCol->addWidget(m_movieCheck);

  m_watchedCheck = new QCheckBox("Already watched", detailsPane);
  optionsCol->addWidget(m_watchedCheck);

  m_ignoreCheck = new QCheckBox("Ignore (move to bottom)", detailsPane);
  optionsCol->addWidget(m_ignoreCheck);

  m_deleteAfterImport = new QCheckBox("Delete selected Chrome bookmark after confirmed import",
                                      detailsPane);
  m_deleteAfterImport->setObjectName(QStringLiteral("bookmarkImportDeleteAfterImport"));
  m_deleteAfterImport->setEnabled(false);
  optionsCol->addWidget(m_deleteAfterImport);

  auto *seasonRow = new QHBoxLayout();
  seasonRow->setContentsMargins(0, 0, 0, 0);
  seasonRow->setSpacing(6);
  seasonRow->addWidget(new QLabel("Last Watched Season:", detailsPane));
  m_seasonSpin = new QSpinBox(detailsPane);
  m_seasonSpin->setRange(0, 99);
  m_seasonSpin->setValue(0);
  seasonRow->addWidget(m_seasonSpin);
  seasonRow->addStretch(1);
  optionsCol->addLayout(seasonRow);

  m_tagsEditor = new CommonUi::TagChipEditor(detailsPane);
  m_tagsEditor->setSuggestions(m_availableTags);
  m_tagsEditor->setMaxRowWidth(280);
  connect(m_tagsEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) {
            m_selectedTags = tags;
            if (m_isRemoving) {
              return;
            }
            const int row = m_listWidget->currentRow();
            if (row >= 0 && row < m_candidates.size()) {
              m_candidates[row].tags = tags;
            }
          });
  optionsCol->addWidget(m_tagsEditor);
  optionsCol->addStretch(1);

  middleRow->addLayout(optionsCol, 0);

  m_notesInput = new QPlainTextEdit(detailsPane);
  m_notesInput->setObjectName("bookmarkImportNotes");
  m_notesInput->setPlaceholderText("Optional notes…");
  m_notesInput->setMinimumHeight(140);
  CommonUi::setStyleVariant(m_notesInput, CommonUi::StyleVariant::Multiline);
  connect(m_notesInput, &QPlainTextEdit::textChanged, this, [this]() {
    if (m_isRemoving) {
      return;
    }
    const int row = m_listWidget->currentRow();
    if (row >= 0 && row < m_candidates.size()) {
      m_candidates[row].notes = m_notesInput->toPlainText().trimmed();
    }
  });
  middleRow->addWidget(m_notesInput, 1);

  detailsLayout->addLayout(middleRow);
  detailsLayout->addStretch(1);

  m_importBtn = new QPushButton("Import to Watchlist (Enter)", detailsPane);
  m_importBtn->setDefault(false);
  m_importBtn->setAutoDefault(false);
  m_importBtn->setIcon(CommonUi::Icons::plus());
  CommonUi::setStyleVariant(m_importBtn, CommonUi::StyleVariant::Success);
  connect(m_importBtn, &QPushButton::clicked, this, &BookmarkImportDialog::onImportClicked);
  detailsLayout->addWidget(m_importBtn);

  m_deleteSourceBtn = new QPushButton(QStringLiteral("Delete selected Chrome bookmark"),
                                      detailsPane);
  m_deleteSourceBtn->setObjectName(QStringLiteral("bookmarkImportDeleteSource"));
  m_deleteSourceBtn->setEnabled(false);
  CommonUi::setStyleVariant(m_deleteSourceBtn, CommonUi::StyleVariant::Danger);
  connect(m_deleteSourceBtn, &QPushButton::clicked, this,
          &BookmarkImportDialog::deleteSelectedSource);
  detailsLayout->addWidget(m_deleteSourceBtn);

  m_addBookmarkBtn = new QPushButton(QStringLiteral("Add Chrome bookmark…"), detailsPane);
  m_addBookmarkBtn->setObjectName(QStringLiteral("bookmarkImportAddChromeBookmark"));
  connect(m_addBookmarkBtn, &QPushButton::clicked, this,
          &BookmarkImportDialog::addChromeBookmark);
  detailsLayout->addWidget(m_addBookmarkBtn);

  connect(m_sourceCombo, &QComboBox::currentIndexChanged, this, [this]() {
    const auto source = selectedSource();
    const bool writable = source.has_value() && isDeletableSource(*source) && m_bookmarkService;
    m_deleteSourceBtn->setEnabled(writable);
    m_deleteAfterImport->setEnabled(writable);
  });

  splitter->addWidget(detailsPane);
  splitter->setSizes({440, 784});

  rootLayout->addWidget(splitter, 1);

  auto *btnRow = new QHBoxLayout();
  btnRow->addStretch(1);
  m_closeBtn = new QPushButton("Close", this);
  m_closeBtn->setAutoDefault(false);
  m_closeBtn->setDefault(false);
  connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  btnRow->addWidget(m_closeBtn);
  rootLayout->addLayout(btnRow);

  setTabOrder(m_listWidget, m_titleEdit);
  setTabOrder(m_titleEdit, m_movieCheck);
  setTabOrder(m_movieCheck, m_watchedCheck);
  setTabOrder(m_watchedCheck, m_ignoreCheck);
  setTabOrder(m_ignoreCheck, m_seasonSpin);
  setTabOrder(m_seasonSpin, m_tagsEditor);
  setTabOrder(m_tagsEditor, m_notesInput);
  setTabOrder(m_notesInput, m_importBtn);
  setTabOrder(m_importBtn, m_closeBtn);
  setTabOrder(m_closeBtn, m_listWidget);

  m_listWidget->installEventFilter(this);
  m_titleEdit->installEventFilter(this);
  m_notesInput->installEventFilter(this);
  m_notesInput->viewport()->installEventFilter(this);
  m_movieCheck->installEventFilter(this);
  m_watchedCheck->installEventFilter(this);
  m_ignoreCheck->installEventFilter(this);
  m_seasonSpin->installEventFilter(this);
  if (m_seasonSpin->findChild<QLineEdit *>()) {
    m_seasonSpin->findChild<QLineEdit *>()->installEventFilter(this);
  }
  m_tagsEditor->installEventFilter(this);
  m_importBtn->installEventFilter(this);
  m_deleteAfterImport->installEventFilter(this);
  m_deleteSourceBtn->installEventFilter(this);
  m_addBookmarkBtn->installEventFilter(this);
  m_closeBtn->installEventFilter(this);
}

void BookmarkImportDialog::loadBookmarks(const QString &path, const QStringList &scanFolders,
                                         const QSet<QString> &existingIds) {
  m_bookmarksPath = path;
  m_scanFolders = scanFolders;
  for (const QString &id : existingIds) {
    m_existingImdbIds.insert(id.toLower());
  }
  refreshCandidates();
}

void BookmarkImportDialog::refreshCandidates(const QString &targetImdbId) {
  QHash<QString, BookmarkCandidate> previous;
  for (const BookmarkCandidate &candidate : m_candidates)
    previous.insert(candidate.id, candidate);

  const QList<BookmarkEntry> entries = m_bookmarkService
                                           ? m_bookmarkService->displayedBookmarks()
                                           : CommonUi::ChromiumBookmarks::load(m_bookmarksPath);
  QList<BookmarkCandidate> refreshed = bookmarkCandidatesFromEntries(
      entries, m_scanFolders, m_existingImdbIds, m_ignoredImdbIds);
  for (BookmarkCandidate &candidate : refreshed) {
    const auto old = previous.constFind(candidate.id);
    if (old == previous.cend())
      continue;
    candidate.title = old->title;
    candidate.notes = old->notes;
    candidate.tags = old->tags;
    candidate.ignored = old->ignored;
  }
  m_candidates = std::move(refreshed);
  repopulateList(targetImdbId);
}

void BookmarkImportDialog::onBookmarkServiceChanged() {
  const QString selectedId = m_listWidget && m_listWidget->currentItem()
                                 ? m_listWidget->currentItem()->data(Qt::UserRole).toString()
                                 : QString();
  refreshCandidates(selectedId);
}

std::optional<BookmarkSourceIdentity> BookmarkImportDialog::selectedSource() const {
  const int row = m_listWidget ? m_listWidget->currentRow() : -1;
  if (row < 0 || row >= m_candidates.size())
    return std::nullopt;
  const int sourceIndex = m_sourceCombo ? m_sourceCombo->currentData().toInt() : -1;
  if (sourceIndex < 0 || sourceIndex >= m_candidates[row].sources.size())
    return std::nullopt;
  return m_candidates[row].sources[sourceIndex];
}

void BookmarkImportDialog::saveIgnoredIds() {
  emit ignoredIdsChanged(m_ignoredImdbIds);
}

void BookmarkImportDialog::resetDetailsView(const QString &placeholder) {
  const QSignalBlocker blockerTitle(m_titleEdit);
  const QSignalBlocker blockerNotes(m_notesInput);
  m_titleEdit->clear();
  m_titleEdit->setPlaceholderText(placeholder);
  m_notesInput->clear();
  m_folderLabel->clear();
  m_sourceCombo->clear();
  m_posterPanel->clearPoster();
  if (m_synopsisEdit) {
    m_synopsisEdit->clear();
  }
  m_selectedTags.clear();
  m_tagsEditor->setTags({});
  m_deleteAfterImport->setChecked(false);
  m_deleteAfterImport->setEnabled(false);
  m_deleteSourceBtn->setEnabled(false);
  m_importBtn->setEnabled(false);
}

void BookmarkImportDialog::repopulateList(const QString &targetImdbId) {
  const int previousRow = m_listWidget ? m_listWidget->currentRow() : -1;
  const int scrollPosition = (m_listWidget && m_listWidget->verticalScrollBar())
                                 ? m_listWidget->verticalScrollBar()->value()
                                 : 0;
  const QString selectedId = !targetImdbId.isEmpty()
                                 ? targetImdbId
                                 : (m_listWidget->currentItem()
                                        ? m_listWidget->currentItem()->data(Qt::UserRole).toString()
                                        : QString());

  std::sort(m_candidates.begin(), m_candidates.end(),
            [](const BookmarkCandidate &a, const BookmarkCandidate &b) {
              if (a.ignored != b.ignored)
                return !a.ignored;
              if (a.dateAdded != b.dateAdded)
                return a.dateAdded > b.dateAdded;
              return a.originalIndex < b.originalIndex;
            });

  const QSignalBlocker blocker(m_listWidget);
  m_listWidget->clear();
  int targetRow = -1;
  for (int i = 0; i < m_candidates.size(); ++i) {
    const auto &c = m_candidates[i];
    auto *item = new QListWidgetItem(c.title, m_listWidget);
    item->setData(Qt::UserRole, c.id);
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    item->setForeground(c.ignored ? themeColor(ColorRole::DimText)
                                  : themeColor(ColorRole::PrimaryText));
    if (c.id == selectedId)
      targetRow = i;
  }

  if (m_listWidget->count() > 0) {
    const int nextRow =
        (targetRow >= 0)
            ? targetRow
            : ((previousRow >= 0) ? std::min(previousRow, m_listWidget->count() - 1) : 0);
    selectCandidateRow(nextRow, scrollPosition);
    m_importBtn->setEnabled(true);
  } else {
    resetDetailsView("No pending bookmarks found matching scanned folders with IMDb URLs.");
    m_listWidget->viewport()->update();
  }
}

void BookmarkImportDialog::selectCandidateRow(int row, int scrollPosition) {
  m_listWidget->doItemsLayout();
  if (QScrollBar *scrollBar = m_listWidget->verticalScrollBar()) {
    scrollBar->setValue(scrollPosition);
  }
  m_listWidget->setCurrentRow(row);
  if (QItemSelectionModel *selectionModel = m_listWidget->selectionModel()) {
    selectionModel->select(m_listWidget->model()->index(row, 0),
                           QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
  onItemSelectionChanged();
  m_listWidget->viewport()->update();
}

bool BookmarkImportDialog::isCandidateIgnored(const QString &imdbId) const {
  return m_ignoredImdbIds.contains(imdbId);
}

void BookmarkImportDialog::toggleIgnoreCandidate(const QString &imdbId) {
  if (imdbId.isEmpty()) {
    return;
  }
  if (m_ignoredImdbIds.contains(imdbId)) {
    m_ignoredImdbIds.remove(imdbId);
  } else {
    m_ignoredImdbIds.insert(imdbId);
  }
  for (BookmarkCandidate &candidate : m_candidates) {
    if (candidate.id == imdbId) {
      candidate.ignored = m_ignoredImdbIds.contains(imdbId);
      break;
    }
  }
  saveIgnoredIds();
  repopulateList(imdbId);
  if (m_listWidget->currentItem() &&
      m_listWidget->currentItem()->data(Qt::UserRole).toString() == imdbId) {
    m_ignoreCheck->setChecked(m_ignoredImdbIds.contains(imdbId));
  }
}

void BookmarkImportDialog::onCandidateItemChanged(QListWidgetItem *item) {
  if (m_isRemoving || !item) {
    return;
  }
  const int row = m_listWidget->row(item);
  if (row < 0 || row >= m_candidates.size()) {
    return;
  }

  const QString title = item->text().trimmed();
  if (title.isEmpty()) {
    const QSignalBlocker blocker(m_listWidget);
    item->setText(m_candidates[row].title);
    return;
  }

  m_candidates[row].title = title;
  if (row == m_listWidget->currentRow() && m_titleEdit->text() != title) {
    const QSignalBlocker blocker(m_titleEdit);
    m_titleEdit->setText(title);
  }
}

void BookmarkImportDialog::onItemSelectionChanged() {
  if (m_isRemoving || m_listWidget->count() != m_candidates.size()) {
    return;
  }

  const int row = m_listWidget->currentRow();
  if (row < 0 || row >= m_candidates.size()) {
    return;
  }

  const BookmarkCandidate &c = m_candidates[row];
  {
    const QSignalBlocker blocker(m_titleEdit);
    m_titleEdit->setText(c.title);
  }
  {
    const QSignalBlocker blocker(m_notesInput);
    m_notesInput->setPlainText(c.notes);
  }
  m_folderLabel->setText(QString("Folder: %1").arg(c.folder));
  m_ignoreCheck->setChecked(isCandidateIgnored(c.id));
  {
    const QSignalBlocker blocker(m_sourceCombo);
    m_sourceCombo->clear();
    for (int i = 0; i < c.sources.size(); ++i) {
      const BookmarkSourceIdentity &source = c.sources.at(i);
      QString label = source.title.isEmpty() ? source.url : source.title;
      if (!c.sources.isEmpty() && source.profileId.isEmpty())
        label = QStringLiteral("Offline · %1").arg(label);
      if (!source.folderPath.isEmpty())
        label += QStringLiteral(" · %1").arg(source.folderPath);
      if (c.sources.size() > 1)
        label.prepend(QStringLiteral("%1. ").arg(i + 1));
      m_sourceCombo->addItem(label, i);
    }
  }
  m_deleteAfterImport->setChecked(false);
  const auto source = selectedSource();
  const bool sourceWritable = source.has_value() && isDeletableSource(*source) && m_bookmarkService;
  m_deleteSourceBtn->setEnabled(sourceWritable);
  m_deleteAfterImport->setEnabled(sourceWritable);

  m_selectedTags = c.tags;
  m_tagsEditor->setTags(c.tags);

  QPixmap pm = m_api->cachedPoster(c.id);
  if (!pm.isNull()) {
    updatePosterDisplay(pm);
  } else {
    updatePosterDisplay(QPixmap());
    if (!m_client) {
      m_api->ensurePoster(c.id, c.title);
    }
  }

  fetchCandidatePreview(c.id);
}

void BookmarkImportDialog::onImportClicked() {
  if (m_isImporting || !m_awaitingImportId.isEmpty()) {
    return;
  }
  m_isImporting = true;
  struct ImportGuard {
    bool &flag;
    ~ImportGuard() { flag = false; }
  } guard{m_isImporting};

  const int row = m_listWidget->currentRow();
  if (row < 0 || row >= m_candidates.size()) {
    return;
  }

  const BookmarkCandidate c = m_candidates[row];
  const bool isMovie = m_movieCheck->isChecked();
  const bool watched = m_watchedCheck->isChecked();
  const bool isIgnored = m_ignoreCheck->isChecked();
  const bool deleteAfterImport = m_deleteAfterImport->isChecked();
  const auto source = selectedSource();
  if (deleteAfterImport && (!source || !isDeletableSource(*source) || !m_bookmarkService)) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark kept"),
                          QStringLiteral("The selected source has no verified Chrome identity, "
                                         "so it cannot be deleted safely."));
    return;
  }
  const QString notes = m_notesInput->toPlainText().trimmed();
  std::optional<quint32> season = std::nullopt;
  if (!isMovie && m_seasonSpin->value() > 0) {
    season = static_cast<quint32>(m_seasonSpin->value());
  }

  if (m_client) {
    // Keep the row and the typed notes until the daemon confirms the create:
    // a refusal must leave the user's input where it was.
    m_awaitingImportId = c.id;
    m_awaitingImportWasIgnored = isIgnored;
    m_awaitingImportDeleteSource = deleteAfterImport;
    m_awaitingImportSource = deleteAfterImport ? source : std::nullopt;
    emit importShow(c.id, c.title, season, isMovie, watched, notes, m_selectedTags, isIgnored);
    return;
  }

  emit importShow(c.id, c.title, season, isMovie, watched, notes, m_selectedTags, isIgnored);
  if (deleteAfterImport) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark kept"),
                          QStringLiteral("This dialog has no Watchlist completion callback, so "
                                         "the Chrome bookmark was not deleted."));
  }
  m_existingImdbIds.insert(c.id.toLower());
  if (!isIgnored && m_ignoredImdbIds.remove(c.id)) {
    saveIgnoredIds();
  }
  resetImportInputs();
  removeImportedCandidate(c.id);
}

void BookmarkImportDialog::onItemAddCompleted(const QString &imdbId, bool success, bool offline,
                                              const QString &error) {
  if (m_awaitingImportId.isEmpty() ||
      imdbId.compare(m_awaitingImportId, Qt::CaseInsensitive) != 0) {
    return;
  }
  const bool wasIgnored = m_awaitingImportWasIgnored;
  const bool deleteSource = m_awaitingImportDeleteSource;
  const auto source = m_awaitingImportSource;
  m_awaitingImportId.clear();
  m_awaitingImportWasIgnored = false;
  m_awaitingImportDeleteSource = false;
  m_awaitingImportSource.reset();
  if (!success && !offline) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark not imported"),
                          error.isEmpty() ? QStringLiteral("The watchlist daemon refused the "
                                                           "item. Your notes and choices are "
                                                           "still here.")
                                          : error);
    return;
  }
  m_existingImdbIds.insert(imdbId.toLower());
  if (deleteSource && offline) {
    CommonUi::showWarning(this, QStringLiteral("Chrome bookmark kept"),
                          QStringLiteral("The Watchlist add is queued offline, so it has not been "
                                         "confirmed by the daemon. The Chrome bookmark was kept; "
                                         "delete it after the import is confirmed."));
  } else if (deleteSource && success && source && m_bookmarkService) {
    QString deletionError;
    const BookmarkEntry bookmark = bookmarkEntryForSource(*source);
    if (m_bookmarkService->enqueueDelete(bookmark, &deletionError).isEmpty()) {
      CommonUi::showWarning(this, QStringLiteral("Imported; Chrome bookmark kept"),
                            deletionError.isEmpty()
                                ? QStringLiteral("The Watchlist import succeeded, but Chrome "
                                                 "deletion could not be queued.")
                                : deletionError);
    }
  }
  if (!wasIgnored && m_ignoredImdbIds.remove(imdbId)) {
    saveIgnoredIds();
  }
  resetImportInputs();
  removeImportedCandidate(imdbId);
}

void BookmarkImportDialog::resetImportInputs() {
  m_notesInput->clear();
  m_movieCheck->setChecked(false);
  m_watchedCheck->setChecked(false);
  m_ignoreCheck->setChecked(false);
  m_seasonSpin->setValue(0);
  m_deleteAfterImport->setChecked(false);
}

void BookmarkImportDialog::deleteSelectedSource() {
  const auto source = selectedSource();
  if (!source || !isDeletableSource(*source) || !m_bookmarkService) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark cannot be deleted safely"),
                          QStringLiteral("Choose a live Chrome bookmark with a verified profile "
                                         "and instance identity."));
    return;
  }
  QString error;
  if (m_bookmarkService->enqueueDelete(bookmarkEntryForSource(*source), &error).isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark not queued"), error);
  }
}

void BookmarkImportDialog::addChromeBookmark() {
  if (!m_bookmarkService) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark service unavailable"),
                          QStringLiteral("Chrome bookmark creation is unavailable here."));
    return;
  }
  BookmarkEditDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  QString error;
  if (m_bookmarkService->enqueueCreate(dialog.url(), dialog.title(), &error).isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Bookmark not queued"), error);
  }
}

void BookmarkImportDialog::removeImportedCandidate(const QString &imdbId) {
  int row = -1;
  for (int i = 0; i < m_listWidget->count(); ++i) {
    if (m_listWidget->item(i)->data(Qt::UserRole).toString().compare(imdbId,
                                                                    Qt::CaseInsensitive) == 0) {
      row = i;
      break;
    }
  }
  if (row < 0) {
    return;
  }

  const int scrollPosition = (m_listWidget && m_listWidget->verticalScrollBar())
                                 ? m_listWidget->verticalScrollBar()->value()
                                 : 0;

  m_isRemoving = true;
  {
    const QSignalBlocker blocker(m_listWidget);
    m_candidates.removeAt(row);
    delete m_listWidget->takeItem(row);
  }
  m_isRemoving = false;

  if (m_listWidget->count() > 0) {
    const int nextRow = std::min(row, m_listWidget->count() - 1);
    const QSignalBlocker blocker(m_listWidget);
    selectCandidateRow(nextRow, scrollPosition);
  } else {
    resetDetailsView("All detected bookmarks have been imported!");
    m_listWidget->viewport()->update();
  }
}

QMenu *BookmarkImportDialog::createContextMenu(int row) {
  if (row < 0 || row >= m_candidates.size()) {
    return nullptr;
  }
  const BookmarkCandidate &c = m_candidates[row];

  CommonUi::ContextMenu::ContextMenuBuilder builder(this);
  builder.addCopyText(MediaItem::providerUrlForId(c.id), QStringLiteral("Copy IMDb URL"));
  if (!c.url.isEmpty() && c.url != MediaItem::providerUrlForId(c.id)) {
    builder.addCopyText(c.url, QStringLiteral("Copy Bookmark URL"));
  }
  builder.addOpenInBrowser(MediaItem::providerUrlForId(c.id), QStringLiteral("Open in IMDb"));
  builder.addSeparator();
  const bool isIgnored = m_ignoredImdbIds.contains(c.id);
  builder.addAction(CommonUi::Icons::themeIcon({isIgnored ? QStringLiteral("edit-undo")
                                                         : QStringLiteral("list-remove")}),
                    isIgnored ? QStringLiteral("Unignore") : QStringLiteral("Ignore"),
                    [this, id = c.id]() { toggleIgnoreCandidate(id); });
  return builder.takeMenu();
}

void BookmarkImportDialog::showContextMenu(const QPoint &pos) {
  auto *item = m_listWidget->itemAt(pos);
  if (!item) {
    return;
  }
  const int row = m_listWidget->row(item);
  if (row < 0 || row >= m_candidates.size()) {
    return;
  }

  QScopedPointer<QMenu> menu(createContextMenu(row));
  if (menu) {
    menu->exec(m_listWidget->viewport()->mapToGlobal(pos));
  }
}

bool BookmarkImportDialog::eventFilter(QObject *obj, QEvent *event) {
  if (event->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(event);

    if (ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter) {
      if (obj == m_titleEdit || obj == m_notesInput ||
          (m_notesInput && obj == m_notesInput->viewport()) || obj == m_seasonSpin ||
          (m_seasonSpin && obj == m_seasonSpin->findChild<QLineEdit *>())) {
        onImportClicked();
        return true;
      }
    }

    const bool isInlineEdit = (m_listWidget && m_listWidget->findChild<QLineEdit *>() != nullptr);
    if (isInlineEdit &&
        (obj == m_listWidget || (m_listWidget && obj == m_listWidget->findChild<QLineEdit *>()))) {
      return QDialog::eventFilter(obj, event);
    }

    const bool isListWidget =
        (obj == m_listWidget || (m_listWidget && obj == m_listWidget->viewport()));
    if (isListWidget) {
      if (ke->key() == Qt::Key_Right || ke->key() == Qt::Key_Tab) {
        m_titleEdit->setFocus();
        m_titleEdit->selectAll();
        return true;
      }
      if (ke->key() == Qt::Key_Up || ke->key() == Qt::Key_Down) {
        return false;
      }
    } else {
      if (ke->key() == Qt::Key_Down) {
        if (obj == m_titleEdit) {
          m_notesInput->setFocus();
          return true;
        }
        focusNextChild();
        return true;
      }
      if (ke->key() == Qt::Key_Up) {
        if (obj == m_notesInput || (m_notesInput && obj == m_notesInput->viewport())) {
          m_titleEdit->setFocus();
          m_titleEdit->selectAll();
          return true;
        }
        if (obj == m_titleEdit) {
          if (m_listWidget) {
            m_listWidget->setFocus();
            return true;
          }
        }
        focusPreviousChild();
        return true;
      }
    }
  }
  return QDialog::eventFilter(obj, event);
}

void BookmarkImportDialog::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    const bool isEditingInline =
        m_listWidget && (m_listWidget->findChild<QLineEdit *>() != nullptr);
    if (isEditingInline) {
      QDialog::keyPressEvent(event);
      return;
    }
    if (m_importBtn && m_importBtn->isEnabled()) {
      onImportClicked();
      event->accept();
      return;
    }
  }
  QDialog::keyPressEvent(event);
}
