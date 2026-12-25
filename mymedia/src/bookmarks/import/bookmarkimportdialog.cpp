#include "bookmarks/import/bookmarkimportdialog.h"
#include <common-qt/ui.h>
#include <common-qt/media.h>
#include "core/models.h"
#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "bookmarks/import/bookmarkimportcontroller.h"
#include "bookmarks/view/bookmarkeditdialog.h"
#include "app/styles.h"
#include <common-qt/browser_launcher.h>
#include <common-qt/dialog_helpers.h>

#include <common-qt/widgets.h>
#include <QScrollBar>

#include <algorithm>

BookmarkImportDialog::BookmarkImportDialog(const QString &bookmarksPath,
                                           const QStringList &scanFolders,
                                           const QSet<QString> &existingImdbIds,
                                           const QStringList &availableTags,
                                           CatalogueController *catalogue, QWidget *parent,
                                           QSet<QString> ignoredImdbIds,
                                           WatchlistClient *client,
                                           BookmarkService *bookmarkService)
    : QDialog(parent), m_catalogue(catalogue), m_availableTags(availableTags) {
  setupUi();
  m_controller = new BookmarkImportController(
      bookmarksPath, scanFolders, existingImdbIds, std::move(ignoredImdbIds), catalogue, client,
      bookmarkService, this);
  connect(m_controller, &BookmarkImportController::importShow, this,
          &BookmarkImportDialog::importShow);
  connect(m_controller, &BookmarkImportController::ignoredIdsChanged, this,
          &BookmarkImportDialog::ignoredIdsChanged);
  connect(m_controller, &BookmarkImportController::warningRequested, this,
          [this](const QString &title, const QString &message) {
            CommonUi::showWarning(this, title, message);
          });
  connect(m_controller, &BookmarkImportController::candidatesChanged, this,
          &BookmarkImportDialog::onCandidatesChanged);
  connect(m_controller, &BookmarkImportController::importCompleted, this,
          &BookmarkImportDialog::onImportCompleted);
  connect(m_controller, &BookmarkImportController::synopsisReady, this,
          &BookmarkImportDialog::onSynopsisReady);
  connect(m_controller, &BookmarkImportController::candidateTagsUpdated, this,
          &BookmarkImportDialog::onCandidateTagsUpdated);
  if (m_catalogue) {
    connect(m_catalogue, &CatalogueController::posterLoaded, this,
            &BookmarkImportDialog::onPosterLoaded);
  }
  repopulateList();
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
    if (!m_controller || row < 0 || row >= m_controller->candidateCount()) {
      return;
    }
    const QString id = m_controller->candidateAt(row)->id;
    const QPixmap poster = m_catalogue ? m_catalogue->cachedPoster(id) : QPixmap();
    if (!poster.isNull()) {
      CommonUi::PreviewDialog::showPreview(poster, m_catalogue->cacheFilePath(id), this);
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
    if (!m_controller || row < 0 || row >= m_controller->candidateCount() ||
        row >= m_listWidget->count() || title.isEmpty()) {
      return;
    }
    m_controller->setCandidateTitle(row, title);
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

  auto *checksGrid = new QGridLayout();
  checksGrid->setContentsMargins(0, 2, 0, 2);
  checksGrid->setHorizontalSpacing(16);
  checksGrid->setVerticalSpacing(4);

  auto *seasonLabel = new QLabel("Season:", detailsPane);
  m_movieCheck = new QCheckBox("Movie", detailsPane);
  m_movieCheck->setToolTip("Treat as a movie (no season tracking)");
  connect(m_movieCheck, &QCheckBox::toggled, this, [this, seasonLabel](bool checked) {
    seasonLabel->setEnabled(!checked);
    m_seasonSpin->setEnabled(!checked);
    if (checked)
      m_seasonSpin->setValue(0);
  });
  checksGrid->addWidget(m_movieCheck, 0, 0);

  m_watchedCheck = new QCheckBox("Watched", detailsPane);
  m_watchedCheck->setToolTip("Mark this title already watched on import");
  checksGrid->addWidget(m_watchedCheck, 0, 1);

  m_ignoreCheck = new QCheckBox("Ignore", detailsPane);
  m_ignoreCheck->setToolTip("Move this bookmark to the bottom of the list");
  checksGrid->addWidget(m_ignoreCheck, 1, 0);

  m_deleteAfterImport = new QCheckBox("Delete bookmark after import", detailsPane);
  m_deleteAfterImport->setObjectName(QStringLiteral("bookmarkImportDeleteAfterImport"));
  m_deleteAfterImport->setToolTip("Delete the selected Chrome bookmark after confirmed import");
  m_deleteAfterImport->setEnabled(false);
  checksGrid->addWidget(m_deleteAfterImport, 1, 1);

  auto *seasonRow = new QHBoxLayout();
  seasonRow->setContentsMargins(0, 0, 0, 0);
  seasonRow->setSpacing(6);
  seasonRow->addWidget(seasonLabel);
  m_seasonSpin = new QSpinBox(detailsPane);
  m_seasonSpin->setRange(0, 99);
  m_seasonSpin->setValue(0);
  seasonRow->addWidget(m_seasonSpin);
  seasonRow->addStretch(1);
  optionsCol->addLayout(checksGrid);
  optionsCol->addLayout(seasonRow);

  m_tagsEditor = new CommonUi::TagChipEditor(detailsPane);
  m_tagsEditor->setSuggestions(m_availableTags);
  connect(m_tagsEditor, &CommonUi::TagChipEditor::tagsChanged, this,
          [this](const QStringList &tags) {
            m_selectedTags = tags;
            if (m_isRemoving) {
              return;
            }
            const int row = m_listWidget->currentRow();
            if (m_controller && row >= 0 && row < m_controller->candidateCount()) {
              m_controller->setCandidateTags(row, tags);
            }
          });
  optionsCol->addWidget(m_tagsEditor);

  middleRow->addLayout(optionsCol, 1);
  detailsLayout->addLayout(middleRow);

  // REGRESSION GUARD: Give notes the full details-pane width instead of
  // squeezing them into a narrow strip beside the checkboxes.
  m_notesInput = new QPlainTextEdit(detailsPane);
  m_notesInput->setObjectName("bookmarkImportNotes");
  m_notesInput->setPlaceholderText("Optional notes…");
  m_notesInput->setMinimumHeight(76);
  m_notesInput->setMaximumHeight(140);
  CommonUi::setStyleVariant(m_notesInput, CommonUi::StyleVariant::Multiline);
  connect(m_notesInput, &QPlainTextEdit::textChanged, this, [this]() {
    if (m_isRemoving) {
      return;
    }
    const int row = m_listWidget->currentRow();
    if (m_controller && row >= 0 && row < m_controller->candidateCount()) {
      m_controller->setCandidateNotes(row, m_notesInput->toPlainText().trimmed());
    }
  });
  detailsLayout->addWidget(m_notesInput);
  detailsLayout->addStretch(1);

  // REGRESSION GUARD: Never stack a full-width destructive delete bar directly
  // beneath the primary Import button. Keep all actions in one horizontal row.
  auto *actionsRow = new QHBoxLayout();
  actionsRow->setSpacing(8);

  m_addBookmarkBtn = new QPushButton(QStringLiteral("Add bookmark…"), detailsPane);
  m_addBookmarkBtn->setObjectName(QStringLiteral("bookmarkImportAddChromeBookmark"));
  CommonUi::setStyleVariant(m_addBookmarkBtn, CommonUi::StyleVariant::Muted);
  connect(m_addBookmarkBtn, &QPushButton::clicked, this,
          &BookmarkImportDialog::addChromeBookmark);
  actionsRow->addWidget(m_addBookmarkBtn);

  m_deleteSourceBtn = new QPushButton(QStringLiteral("Delete bookmark"), detailsPane);
  m_deleteSourceBtn->setObjectName(QStringLiteral("bookmarkImportDeleteSource"));
  m_deleteSourceBtn->setToolTip(QStringLiteral("Delete selected Chrome bookmark"));
  m_deleteSourceBtn->setEnabled(false);
  CommonUi::setStyleVariant(m_deleteSourceBtn, CommonUi::StyleVariant::Error);
  connect(m_deleteSourceBtn, &QPushButton::clicked, this,
          &BookmarkImportDialog::deleteSelectedSource);
  actionsRow->addWidget(m_deleteSourceBtn);

  actionsRow->addStretch(1);

  m_importBtn = new QPushButton("Import to Watchlist", detailsPane);
  m_importBtn->setToolTip("Import selected bookmark to Watchlist (Enter)");
  m_importBtn->setDefault(false);
  m_importBtn->setAutoDefault(false);
  m_importBtn->setIcon(CommonUi::Icons::plus());
  CommonUi::setStyleVariant(m_importBtn, CommonUi::StyleVariant::Success);
  connect(m_importBtn, &QPushButton::clicked, this, &BookmarkImportDialog::onImportClicked);
  actionsRow->addWidget(m_importBtn);

  detailsLayout->addLayout(actionsRow);

  connect(m_sourceCombo, &QComboBox::currentIndexChanged, this, [this]() {
    const auto source = selectedSource();
    const bool writable = source.has_value() &&
                          BookmarkImportController::isDeletableSource(*source) && m_controller &&
                          m_controller->bookmarkServiceAvailable();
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

int BookmarkImportDialog::candidateCount() const {
  return m_controller ? m_controller->candidateCount() : 0;
}

bool BookmarkImportDialog::isCandidateIgnored(const QString &imdbId) const {
  return m_controller && m_controller->isIgnored(imdbId);
}

QSet<QString> BookmarkImportDialog::ignoredImdbIds() const {
  return m_controller ? m_controller->ignoredIds() : QSet<QString>();
}

QString BookmarkImportDialog::cachedSynopsis(const QString &imdbId) const {
  return m_controller ? m_controller->cachedSynopsis(imdbId) : QString();
}

void BookmarkImportDialog::onCandidatesChanged(const QString &targetImdbId) {
  repopulateList(targetImdbId);
}

void BookmarkImportDialog::onImportCompleted(const QString &imdbId) {
  resetImportInputs();
  removeImportedCandidate(imdbId);
}

std::optional<BookmarkSourceIdentity> BookmarkImportDialog::selectedSource() const {
  const int row = m_listWidget ? m_listWidget->currentRow() : -1;
  if (!m_controller || row < 0 || row >= m_controller->candidateCount())
    return std::nullopt;
  const BookmarkCandidate *candidate = m_controller->candidateAt(row);
  const int sourceIndex = m_sourceCombo ? m_sourceCombo->currentData().toInt() : -1;
  if (sourceIndex < 0 || sourceIndex >= candidate->sources.size())
    return std::nullopt;
  return candidate->sources[sourceIndex];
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

  const QSignalBlocker blocker(m_listWidget);
  m_listWidget->clear();
  int targetRow = -1;
  const int count = m_controller ? m_controller->candidateCount() : 0;
  for (int i = 0; i < count; ++i) {
    const BookmarkCandidate &c = *m_controller->candidateAt(i);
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
    if (m_controller) {
      m_controller->setActiveCandidate(QString());
    }
    resetDetailsView("No pending bookmarks found matching scanned folders with IMDb URLs.");
    m_listWidget->viewport()->update();
  }
}

void BookmarkImportDialog::selectCandidateRow(int row, int scrollPosition) {
  m_listWidget->doItemsLayout();
  m_listWidget->setCurrentRow(row);
  if (QItemSelectionModel *selectionModel = m_listWidget->selectionModel()) {
    selectionModel->select(m_listWidget->model()->index(row, 0),
                           QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  }
  // Restore the saved viewport offset after the selection settled: setting the
  // current row can first nudge the scrollbar to reveal that row, which would
  // lose the user's exact scroll position.
  if (QScrollBar *scrollBar = m_listWidget->verticalScrollBar()) {
    scrollBar->setValue(scrollPosition);
  }
  m_listWidget->scrollToItem(m_listWidget->item(row), QAbstractItemView::EnsureVisible);
  onItemSelectionChanged();
  m_listWidget->viewport()->update();
}

void BookmarkImportDialog::toggleIgnoreCandidate(const QString &imdbId) {
  if (!m_controller || imdbId.isEmpty()) {
    return;
  }
  m_controller->toggleIgnored(imdbId);
  if (m_listWidget->currentItem() &&
      m_listWidget->currentItem()->data(Qt::UserRole).toString() == imdbId) {
    m_ignoreCheck->setChecked(m_controller->isIgnored(imdbId));
  }
}

void BookmarkImportDialog::onCandidateItemChanged(QListWidgetItem *item) {
  if (m_isRemoving || !item) {
    return;
  }
  const int row = m_listWidget->row(item);
  if (!m_controller || row < 0 || row >= m_controller->candidateCount()) {
    return;
  }

  const QString title = item->text().trimmed();
  if (title.isEmpty()) {
    const QSignalBlocker blocker(m_listWidget);
    item->setText(m_controller->candidateAt(row)->title);
    return;
  }

  m_controller->setCandidateTitle(row, title);
  if (row == m_listWidget->currentRow() && m_titleEdit->text() != title) {
    const QSignalBlocker blocker(m_titleEdit);
    m_titleEdit->setText(title);
  }
}

void BookmarkImportDialog::onItemSelectionChanged() {
  if (m_isRemoving || !m_controller || m_listWidget->count() != m_controller->candidateCount()) {
    return;
  }

  const int row = m_listWidget->currentRow();
  if (row < 0 || row >= m_controller->candidateCount()) {
    return;
  }

  const BookmarkCandidate &c = *m_controller->candidateAt(row);
  m_controller->setActiveCandidate(c.id);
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
  const bool sourceWritable = source.has_value() &&
                              BookmarkImportController::isDeletableSource(*source) &&
                              m_controller->bookmarkServiceAvailable();
  m_deleteSourceBtn->setEnabled(sourceWritable);
  m_deleteAfterImport->setEnabled(sourceWritable);

  m_selectedTags = c.tags;
  m_tagsEditor->setTags(c.tags);

  QPixmap pm = m_catalogue ? m_catalogue->cachedPoster(c.id) : QPixmap();
  if (!pm.isNull()) {
    updatePosterDisplay(pm);
  } else {
    updatePosterDisplay(QPixmap());
    if (m_catalogue && !m_controller->hasLibraryClient()) {
    m_catalogue->ensurePoster(c.id, c.title);
  }
  }

  fetchCandidatePreview(c.id);
}

void BookmarkImportDialog::onImportClicked() {
  if (m_isImporting || !m_controller || m_controller->importInFlight()) {
    return;
  }
  m_isImporting = true;
  struct ImportGuard {
    bool &flag;
    ~ImportGuard() { flag = false; }
  } guard{m_isImporting};

  const int row = m_listWidget->currentRow();
  if (row < 0 || row >= m_controller->candidateCount()) {
    return;
  }

  const BookmarkCandidate c = *m_controller->candidateAt(row);
  const bool isMovie = m_movieCheck->isChecked();
  const bool watched = m_watchedCheck->isChecked();
  const bool isIgnored = m_ignoreCheck->isChecked();
  const bool deleteAfterImport = m_deleteAfterImport->isChecked();
  const auto source = selectedSource();
  const QString notes = m_notesInput->toPlainText().trimmed();
  std::optional<quint32> season = std::nullopt;
  if (!isMovie && m_seasonSpin->value() > 0) {
    season = static_cast<quint32>(m_seasonSpin->value());
  }

  BookmarkImportRequest request;
  request.id = c.id;
  request.title = c.title;
  request.season = season;
  request.isMovie = isMovie;
  request.watched = watched;
  request.notes = notes;
  request.tags = m_selectedTags;
  request.isIgnored = isIgnored;
  request.deleteAfterImport = deleteAfterImport;
  request.source = source;
  m_controller->startImport(request);
}

void BookmarkImportDialog::resetImportInputs() {
  {
    const QSignalBlocker blocker(m_notesInput);
    m_notesInput->clear();
  }
  m_movieCheck->setChecked(false);
  m_watchedCheck->setChecked(false);
  m_ignoreCheck->setChecked(false);
  m_seasonSpin->setValue(0);
  m_deleteAfterImport->setChecked(false);
}

void BookmarkImportDialog::deleteSelectedSource() {
  if (m_controller) {
    m_controller->deleteSource(selectedSource());
  }
}

void BookmarkImportDialog::addChromeBookmark() {
  if (!m_controller || !m_controller->ensureBookmarkServiceUsable()) {
    return;
  }
  BookmarkEditDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted)
    return;
  m_controller->createChromeBookmark(dialog.url(), dialog.title());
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
    m_controller->removeCandidate(imdbId);
    delete m_listWidget->takeItem(row);
  }
  m_isRemoving = false;

  if (m_listWidget->count() > 0) {
    const int nextRow = std::min(row, m_listWidget->count() - 1);
    const QSignalBlocker blocker(m_listWidget);
    selectCandidateRow(nextRow, scrollPosition);
  } else {
    if (m_controller) {
      m_controller->setActiveCandidate(QString());
    }
    resetDetailsView("All detected bookmarks have been imported!");
    m_listWidget->viewport()->update();
  }
}

QMenu *BookmarkImportDialog::createContextMenu(int row) {
  if (!m_controller || row < 0 || row >= m_controller->candidateCount()) {
    return nullptr;
  }
  const BookmarkCandidate &c = *m_controller->candidateAt(row);

  CommonUi::ContextMenu::ContextMenuBuilder builder(this);
  builder.addCopyText(MediaItem::providerUrlForId(c.id), QStringLiteral("Copy IMDb URL"));
  if (!c.url.isEmpty() && c.url != MediaItem::providerUrlForId(c.id)) {
    builder.addCopyText(c.url, QStringLiteral("Copy Bookmark URL"));
  }
  builder.addOpenInBrowser(MediaItem::providerUrlForId(c.id), QStringLiteral("Open in IMDb"));
  builder.addSeparator();
  const bool isIgnored = m_controller->isIgnored(c.id);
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
  if (row < 0 || !m_controller || row >= m_controller->candidateCount()) {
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
