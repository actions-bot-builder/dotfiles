#include "library/bookmarkviewerwidget.h"
#include <common-qt/core.h>
#include <common-qt/ui.h>
#include "library/bookmarkdelegate.h"
#include "library/bookmarkeditdialog.h"
#include "library/bookmarkmodel.h"
#include "library/bookmarkservice.h"
#include "core/styles.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/widgets.h>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QItemSelection>
#include <QListWidget>
#include <QKeyEvent>
#include <QKeySequence>
#include <QScrollBar>
#include <QSet>

#include <algorithm>
#include <utility>

namespace {

bool canDeleteBookmark(const BookmarkEntry &entry) {
  return !entry.profileId.isEmpty() && !entry.id.isEmpty() &&
         !entry.id.startsWith(QStringLiteral("pending:")) && !entry.parentId.isEmpty() &&
         !entry.url.isEmpty() && entry.dateAdded > 0 && entry.unmodifiableKnown &&
         !entry.unmodifiable;
}

QString bookmarkViewKey(const BookmarkEntry &entry) {
  QString key = entry.profileId + QChar(0x1f) + entry.id;
  if (entry.id.isEmpty()) {
    key += QChar(0x1f) + entry.parentId + QChar(0x1f) + entry.url + QChar(0x1f) + entry.title +
           QChar(0x1f) + entry.folderPath + QChar(0x1f) + QString::number(entry.dateAdded);
  }
  return key;
}

} // namespace

BookmarkViewerWidget::BookmarkViewerWidget(const Config &config, BookmarkService *service,
                                           QWidget *parent)
    : QWidget(parent), m_config(config), m_service(service) {
  setupUi();
  if (m_service) {
    connect(m_service, &BookmarkService::stateChanged, this,
            &BookmarkViewerWidget::onServiceStateChanged);
    connect(m_service, &BookmarkService::serviceError, this, [this](const QString &message) {
      m_header->setStatusText(message);
    });
  }
  rebuildEntries();
}

BookmarkViewerWidget::~BookmarkViewerWidget() = default;

void BookmarkViewerWidget::initialize() {
  if (m_initialized) {
    return;
  }
  m_initialized = true;

  startLoad();
}

void BookmarkViewerWidget::reload() {
  startLoad();
}

void BookmarkViewerWidget::startLoad() {
  rebuildEntries();
}

void BookmarkViewerWidget::focusSearch() {
  m_header->searchEdit()->setFocus();
  m_header->searchEdit()->selectAll();
}

void BookmarkViewerWidget::setupUi() {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 8, 0, 8);
  rootLayout->setSpacing(8);

  m_header = new CommonUi::SearchFilterHeader(this);
  m_header->setSearchPlaceholder("Type to search bookmarks by title, URL, and folder…");
  m_header->setFilterDebounceInterval(80);
  m_header->setStatusText("Loading bookmarks…");
  CommonUi::setStyleVariant(m_header->statusLabel(), CommonUi::StyleVariant::Muted);
  m_header->searchEdit()->installEventFilter(this);

  m_searchTitleCheck = m_header->addOptionCheckbox("Search Title", true);
  m_searchUrlCheck = m_header->addOptionCheckbox("Search URL", true);
  m_searchPathCheck = m_header->addOptionCheckbox("Search Path", true);

  rootLayout->addWidget(m_header);

  connect(m_header->searchEdit(), &CommonUi::SearchLineEdit::filterQueued, this,
          &BookmarkViewerWidget::applyFilter);
  connect(m_searchTitleCheck, &QCheckBox::toggled, this, [this]() { m_header->searchEdit()->queueFilter(); });
  connect(m_searchUrlCheck, &QCheckBox::toggled, this, [this]() { m_header->searchEdit()->queueFilter(); });
  connect(m_searchPathCheck, &QCheckBox::toggled, this, [this]() { m_header->searchEdit()->queueFilter(); });

  auto *splitter = new CommonUi::GripSplitter(Qt::Horizontal, this);

  m_listView = new QListView(this);
  m_listView->setUniformItemSizes(true);
  m_listView->setLayoutMode(QListView::Batched);
  m_listView->setBatchSize(50);
  m_listView->setSelectionMode(QAbstractItemView::ExtendedSelection);
  auto *delegate = new BookmarkItemDelegate(this);
  m_listView->setItemDelegate(delegate);
  auto *highlighter = new CommonUi::SearchHighlighter(this);
  highlighter->attach(m_header->searchEdit());
  highlighter->attachView(m_listView);
  delegate->setSearchHighlighter(highlighter);
  m_listView->installEventFilter(this);
  m_listView->setContextMenuPolicy(Qt::CustomContextMenu);
  connect(m_listView, &QListView::customContextMenuRequested, this,
          &BookmarkViewerWidget::showContextMenu);

  m_model = new BookmarkModel(this);
  m_listView->setModel(m_model);
  auto *searchController = new CommonUi::SearchListController(m_header->searchEdit(), m_listView, this);
  searchController->setOptions({
      .searchNavigationMovesSelection = true,
      .focusListOnSearchNavigation = false,
      .listUpToSearch = false,
      .flushSearchBeforeActivate = true,
      .typeToSearch = true,
  });
  connect(searchController, &CommonUi::SearchListController::searchFlushed, this,
          &BookmarkViewerWidget::applyFilter);
  connect(searchController, &CommonUi::SearchListController::activated, this,
          &BookmarkViewerWidget::openSelected);

  connect(m_listView->selectionModel(), &QItemSelectionModel::selectionChanged, this,
          &BookmarkViewerWidget::onSelectionChanged);
  connect(m_listView, &QListView::activated, this, &BookmarkViewerWidget::openSelected);

  splitter->addWidget(m_listView);

  auto *previewContainer = new QWidget(this);
  auto *previewLayout = new QVBoxLayout(previewContainer);
  previewLayout->setContentsMargins(6, 0, 0, 0);
  previewLayout->setSpacing(8);

  auto *titleHeading = new QLabel("Title", previewContainer);
  CommonUi::setStyleVariant(titleHeading, CommonUi::StyleVariant::Section);
  previewLayout->addWidget(titleHeading);

  m_detailTitle = new QPlainTextEdit(previewContainer);
  m_detailTitle->setReadOnly(true);
  m_detailTitle->setLineWrapMode(QPlainTextEdit::WidgetWidth);
  m_detailTitle->setFixedHeight(m_detailTitle->fontMetrics().lineSpacing() * 3 +
                                2 * (m_detailTitle->frameWidth() + 4));
  previewLayout->addWidget(m_detailTitle);

  auto *urlHeading = new QLabel("URL", previewContainer);
  CommonUi::setStyleVariant(urlHeading, CommonUi::StyleVariant::Section);
  previewLayout->addWidget(urlHeading);

  m_detailUrl = new QPlainTextEdit(previewContainer);
  m_detailUrl->setReadOnly(true);
  previewLayout->addWidget(m_detailUrl, 1);

  auto *folderHeading = new QLabel("Folder", previewContainer);
  CommonUi::setStyleVariant(folderHeading, CommonUi::StyleVariant::Section);
  previewLayout->addWidget(folderHeading);

  m_detailFolder = new QLineEdit(previewContainer);
  m_detailFolder->setReadOnly(true);
  previewLayout->addWidget(m_detailFolder);

  auto *dateAddedHeading = new QLabel("Date added", previewContainer);
  CommonUi::setStyleVariant(dateAddedHeading, CommonUi::StyleVariant::Section);
  previewLayout->addWidget(dateAddedHeading);

  m_detailDateAdded = new QLineEdit(previewContainer);
  m_detailDateAdded->setReadOnly(true);
  previewLayout->addWidget(m_detailDateAdded);

  auto *copyButtonsLayout = new QHBoxLayout();
  auto *copyTitleButton = new QPushButton("Copy Title", previewContainer);
  auto *copyUrlButton = new QPushButton("Copy URL", previewContainer);
  connect(copyTitleButton, &QPushButton::clicked, this, [this]() { copySelected(true); });
  connect(copyUrlButton, &QPushButton::clicked, this, [this]() { copySelected(false); });
  copyButtonsLayout->addWidget(copyTitleButton);
  copyButtonsLayout->addWidget(copyUrlButton);
  previewLayout->addLayout(copyButtonsLayout);

  m_openBtn = new QPushButton("Open Selected (Enter)", previewContainer);
  connect(m_openBtn, &QPushButton::clicked, this, &BookmarkViewerWidget::openSelected);
  previewLayout->addWidget(m_openBtn);

  auto *editButtonsLayout = new QHBoxLayout();
  m_addBtn = new QPushButton("Add Bookmark", previewContainer);
  m_addBtn->setObjectName(QStringLiteral("bookmarkAdd"));
  connect(m_addBtn, &QPushButton::clicked, this, &BookmarkViewerWidget::addBookmark);
  m_deleteBtn = new QPushButton("Delete Selected", previewContainer);
  m_deleteBtn->setObjectName(QStringLiteral("bookmarkDelete"));
  CommonUi::setStyleVariant(m_deleteBtn, CommonUi::StyleVariant::Danger);
  connect(m_deleteBtn, &QPushButton::clicked, this, &BookmarkViewerWidget::deleteSelected);
  editButtonsLayout->addWidget(m_addBtn);
  editButtonsLayout->addWidget(m_deleteBtn);
  m_operationsBtn = new QPushButton("Bookmark Events", previewContainer);
  connect(m_operationsBtn, &QPushButton::clicked, this, &BookmarkViewerWidget::reviewOperations);
  editButtonsLayout->addWidget(m_operationsBtn);
  previewLayout->addLayout(editButtonsLayout);

  splitter->addWidget(previewContainer);
  splitter->setSizes({880, 520});

  rootLayout->addWidget(splitter, 1);

  const auto addToggleShortcut = [this](const QKeySequence &sequence, QCheckBox *checkbox) {
    auto *shortcut = new QShortcut(sequence, this);
    connect(shortcut, &QShortcut::activated, checkbox, &QCheckBox::toggle);
  };
  addToggleShortcut(QKeySequence("Ctrl+1"), m_searchTitleCheck);
  addToggleShortcut(QKeySequence("Ctrl+2"), m_searchUrlCheck);
  addToggleShortcut(QKeySequence("Ctrl+3"), m_searchPathCheck);
}

void BookmarkViewerWidget::onServiceStateChanged() { rebuildEntries(); }

void BookmarkViewerWidget::rebuildEntries() {
  const bool hadEntries = m_model->totalCount() > 0;
  const int scrollPosition = m_listView->verticalScrollBar()->value();
  const QModelIndex oldCurrentIndex = m_listView->currentIndex();
  const int oldCurrentRow = oldCurrentIndex.row();
  QString currentKey;
  if (const BookmarkEntry *entry = m_model->entryAt(oldCurrentRow))
    currentKey = bookmarkViewKey(*entry);

  QSet<QString> selectedKeys;
  for (const QModelIndex &index : m_listView->selectionModel()->selectedIndexes()) {
    if (const BookmarkEntry *entry = m_model->entryAt(index.row()))
      selectedKeys.insert(bookmarkViewKey(*entry));
  }

  m_model->setEntries(m_service ? m_service->displayedBookmarks() : QList<BookmarkEntry>{});
  if (!hadEntries) {
    applyFilter();
    return;
  }

  m_model->setFilter(m_header->searchEdit()->text(), m_searchTitleCheck->isChecked(),
                     m_searchUrlCheck->isChecked(), m_searchPathCheck->isChecked());

  QItemSelectionModel *selectionModel = m_listView->selectionModel();
  selectionModel->clearSelection();
  QModelIndex currentIndex;
  bool restoredSelection = false;
  for (int row = 0; row < m_model->rowCount(); ++row) {
    const BookmarkEntry *entry = m_model->entryAt(row);
    if (!entry)
      continue;
    const QString key = bookmarkViewKey(*entry);
    const QModelIndex index = m_model->index(row, 0);
    if (key == currentKey)
      currentIndex = index;
    if (selectedKeys.contains(key)) {
      selectionModel->select(index, QItemSelectionModel::Select | QItemSelectionModel::Rows);
      restoredSelection = true;
    }
  }

  if (!currentIndex.isValid() && oldCurrentRow >= 0 && m_model->rowCount() > 0) {
    const int row = std::clamp(oldCurrentRow, 0, m_model->rowCount() - 1);
    currentIndex = m_model->index(row, 0);
    if (!restoredSelection && !selectedKeys.isEmpty())
      selectionModel->select(currentIndex, QItemSelectionModel::Select | QItemSelectionModel::Rows);
  }
  if (currentIndex.isValid()) {
    selectionModel->setCurrentIndex(currentIndex, QItemSelectionModel::NoUpdate);
    m_anchorRow = currentIndex.row();
  }

  m_listView->verticalScrollBar()->setValue(scrollPosition);
  updateCountLabel();
  updateDetails();
}

void BookmarkViewerWidget::addBookmark() {
  BookmarkEditDialog dialog(this);
  if (dialog.exec() != QDialog::Accepted)
    return;

  QString error;
  if (!m_service || m_service->enqueueCreate(dialog.url(), dialog.title(), &error).isEmpty()) {
    CommonUi::showError(this, QStringLiteral("Bookmark not queued"),
                        error.isEmpty() ? QStringLiteral("Bookmark service is unavailable.")
                                        : error);
    return;
  }
}

void BookmarkViewerWidget::deleteSelected() {
  QModelIndexList selected = m_listView->selectionModel()->selectedIndexes();
  if (selected.isEmpty() && m_listView->currentIndex().isValid())
    selected.append(m_listView->currentIndex());

  QList<BookmarkEntry> entries;
  int eligible = 0;
  for (const QModelIndex &index : selected) {
    const BookmarkEntry *entry = m_model->entryAt(index.row());
    if (!entry || entry->id.isEmpty() || entry->id.startsWith(QStringLiteral("pending:")))
      continue;
    entries.append(*entry);
    if (canDeleteBookmark(*entry))
      ++eligible;
  }

  if (entries.isEmpty())
    return;
  if (eligible == 0) {
    CommonUi::showWarning(this, QStringLiteral("No bookmarks can be deleted"),
                          QStringLiteral("The selected entries are managed or lack verified "
                                         "Chrome profile and permission metadata."));
    return;
  }
  int skipped = 0;
  QString error;
  const int queued = m_service
                         ? m_service->enqueueDeleteMany(entries, &skipped, &error)
                         : -1;
  if (queued < 0) {
    CommonUi::showError(this, QStringLiteral("Bookmark deletion not queued"), error);
    return;
  }
  if (skipped > 0) {
    CommonUi::showWarning(this, QStringLiteral("Some bookmarks were skipped"),
                          QStringLiteral("%1 bookmark(s) lacked verified writable Chrome "
                                         "identity and were not queued. %2 deletion(s) were "
                                         "queued.")
                              .arg(skipped)
                              .arg(queued));
  }
}

void BookmarkViewerWidget::applyFilter() {
  m_model->setFilter(m_header->searchEdit()->text(), m_searchTitleCheck->isChecked(),
                     m_searchUrlCheck->isChecked(), m_searchPathCheck->isChecked());
  selectFirst();
  updateCountLabel();
  updateDetails();
}

void BookmarkViewerWidget::selectFirst() {
  if (m_model->rowCount() > 0) {
    const QModelIndex first = m_model->index(0, 0);
    m_listView->setCurrentIndex(first);
    if (m_listView->selectionModel()) {
      m_listView->selectionModel()->select(first, QItemSelectionModel::ClearAndSelect |
                                                      QItemSelectionModel::Rows);
    }
    m_anchorRow = 0;
  }
}

void BookmarkViewerWidget::selectAllFiltered() {
  const int total = m_model->rowCount();
  if (total <= 0) {
    return;
  }

  const QItemSelection allRange(m_model->index(0, 0), m_model->index(total - 1, 0));
  if (m_listView->selectionModel()) {
    m_listView->selectionModel()->select(allRange, QItemSelectionModel::ClearAndSelect |
                                                       QItemSelectionModel::Rows);
  }
  m_anchorRow = 0;
}

void BookmarkViewerWidget::copySelected(bool copyTitle) {
  CommonUi::ModelUtils::copySelectedRowsText(
      m_listView, Qt::DisplayRole, [this, copyTitle](const QModelIndex &index) {
        const BookmarkEntry *entry = m_model->entryAt(index.row());
        if (!entry) {
          return QString();
        }
        return copyTitle ? entry->title : entry->url;
      });
}

void BookmarkViewerWidget::updateCountLabel() {
  QString text = QString("Showing %1 of %2 bookmarks")
                     .arg(m_model->matchedCount())
                     .arg(m_model->totalCount());
  int pending = 0;
  int waitingForProfile = 0;
  int unresolved = 0;
  int remoteEvents = 0;
  if (m_service) {
    const QString activeProfile = m_service->profileId();
    for (const BookmarkOutbox::Entry &entry : m_service->operations()) {
      if (entry.originNodeId != m_service->localNodeId()) {
        ++remoteEvents;
        continue;
      }
      if (entry.status == BookmarkBridge::Status::Pending ||
          entry.status == BookmarkBridge::Status::Applying) {
        if (entry.status == BookmarkBridge::Status::Pending && !activeProfile.isEmpty() &&
            entry.operation.profileId != activeProfile) {
          ++waitingForProfile;
        } else {
          ++pending;
        }
      }
      if (entry.status == BookmarkBridge::Status::RetryableFailure ||
          entry.status == BookmarkBridge::Status::PermanentFailure ||
          entry.status == BookmarkBridge::Status::Conflict ||
          entry.status == BookmarkBridge::Status::ProfileMismatch ||
          entry.status == BookmarkBridge::Status::OutcomeUnknown ||
          entry.status == BookmarkBridge::Status::NeedsReview)
        ++unresolved;
    }
    text += QStringLiteral(" · %1").arg(m_service->statusText());
  }
  if (pending > 0)
    text += QStringLiteral(" · %1 pending").arg(pending);
  if (waitingForProfile > 0)
    text += QStringLiteral(" · %1 waiting for matching Chrome profile").arg(waitingForProfile);
  if (unresolved > 0)
    text += QStringLiteral(" · %1 need review").arg(unresolved);
  if (remoteEvents > 0)
    text += QStringLiteral(" · %1 events from other machines").arg(remoteEvents);
  m_header->setStatusText(text);
  if (m_operationsBtn)
    m_operationsBtn->setText(QStringLiteral("Bookmark Events (%1)")
                                 .arg(m_service ? m_service->operations().size() : 0));
}

void BookmarkViewerWidget::reviewOperations() {
  if (!m_service)
    return;
  QDialog dialog(this);
  dialog.setWindowTitle(QStringLiteral("Bookmark operation events"));
  dialog.resize(720, 420);
  auto *layout = new QVBoxLayout(&dialog);
  auto *list = new QListWidget(&dialog);
  layout->addWidget(list, 1);
  const auto populate = [this, list]() {
    const QString selectedId = list->currentItem()
                                   ? list->currentItem()->data(Qt::UserRole).toString()
                                   : QString();
    list->clear();
    int selectedRow = -1;
    for (const BookmarkOutbox::Entry &entry : m_service->operations()) {
      QString title = entry.operation.title.isEmpty() ? entry.operation.url
                                                       : entry.operation.title;
      if (title.isEmpty())
        title = entry.operation.bookmarkId;
      const bool local = entry.originNodeId == m_service->localNodeId();
      QString status = BookmarkBridge::statusName(entry.status);
      if (!local) {
        status = QStringLiteral("remote · %1").arg(status);
      } else if (entry.status == BookmarkBridge::Status::Pending &&
          entry.operation.profileId != m_service->profileId()) {
        status = QStringLiteral("waiting for profile %1").arg(entry.operation.profileId.left(8));
      }
      const QString line = QStringLiteral("%1 · %2 · %3 · %4")
                               .arg(status,
                                    entry.operation.action == BookmarkBridge::Action::Create
                                        ? QStringLiteral("Create")
                                        : QStringLiteral("Delete"),
                                    entry.originNodeId, title);
      auto *item = new QListWidgetItem(line, list);
      item->setData(Qt::UserRole, entry.operation.operationId);
      item->setData(Qt::UserRole + 1, static_cast<int>(entry.status));
      item->setData(Qt::UserRole + 2, entry.originNodeId);
      item->setToolTip(entry.error);
      if (entry.operation.operationId == selectedId)
        selectedRow = list->row(item);
    }
    if (selectedRow >= 0)
      list->setCurrentRow(selectedRow);
  };
  populate();

  auto *actions = new QHBoxLayout();
  auto *retry = new QPushButton(QStringLiteral("Retry"), &dialog);
  auto *cancel = new QPushButton(QStringLiteral("Cancel unsent"), &dialog);
  auto *dismiss = new QPushButton(QStringLiteral("Dismiss / mark reviewed"), &dialog);
  auto *close = new QPushButton(QStringLiteral("Close"), &dialog);
  actions->addWidget(retry);
  actions->addWidget(cancel);
  actions->addWidget(dismiss);
  actions->addStretch(1);
  actions->addWidget(close);
  layout->addLayout(actions);

  const auto selectedOperation = [list]() {
    return list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
  };
  const auto updateActions = [this, list, retry, cancel, dismiss]() {
    const QListWidgetItem *item = list->currentItem();
    const bool local = item &&
                       item->data(Qt::UserRole + 2).toString() == m_service->localNodeId();
    const auto status = item ? static_cast<BookmarkBridge::Status>(
                                   item->data(Qt::UserRole + 1).toInt())
                             : BookmarkBridge::Status::NeedsReview;
    retry->setEnabled(local && status == BookmarkBridge::Status::RetryableFailure);
    cancel->setEnabled(local && status == BookmarkBridge::Status::Pending);
    dismiss->setEnabled(local &&
                        (status == BookmarkBridge::Status::RetryableFailure ||
                         status == BookmarkBridge::Status::PermanentFailure ||
                         status == BookmarkBridge::Status::Conflict ||
                         status == BookmarkBridge::Status::ProfileMismatch ||
                         status == BookmarkBridge::Status::OutcomeUnknown ||
                         status == BookmarkBridge::Status::NeedsReview));
  };
  connect(list, &QListWidget::currentRowChanged, &dialog, [updateActions]() {
    updateActions();
  });
  connect(m_service, &BookmarkService::operationsChanged, &dialog,
          [populate, updateActions]() {
            populate();
            updateActions();
          });
  updateActions();
  connect(retry, &QPushButton::clicked, &dialog, [this, &dialog, selectedOperation, populate]() {
    QString error;
    if (!m_service->retry(selectedOperation(), &error))
      CommonUi::showWarning(&dialog, QStringLiteral("Operation not retried"), error);
    populate();
  });
  connect(cancel, &QPushButton::clicked, &dialog,
          [this, &dialog, selectedOperation, populate]() {
            QString error;
            if (!m_service->cancelUnsent(selectedOperation(), &error))
              CommonUi::showWarning(&dialog, QStringLiteral("Operation not cancelled"), error);
            populate();
          });
  connect(dismiss, &QPushButton::clicked, &dialog,
          [this, &dialog, selectedOperation, populate]() {
            QString error;
            if (!m_service->dismissUnresolved(selectedOperation(), &error))
              CommonUi::showWarning(&dialog, QStringLiteral("Operation not dismissed"), error);
            populate();
          });
  connect(close, &QPushButton::clicked, &dialog, &QDialog::accept);
  dialog.exec();
}

void BookmarkViewerWidget::updateDetails() {
  const QModelIndexList selected = m_listView->selectionModel()->selectedIndexes();
  QModelIndexList deletionCandidates = selected;
  if (deletionCandidates.isEmpty() && m_listView->currentIndex().isValid())
    deletionCandidates.append(m_listView->currentIndex());
  m_deleteBtn->setEnabled(std::any_of(
      deletionCandidates.cbegin(), deletionCandidates.cend(), [this](const QModelIndex &index) {
        const BookmarkEntry *entry = m_model->entryAt(index.row());
        return entry && canDeleteBookmark(*entry);
      }));
  if (selected.size() > 1) {
    m_detailTitle->setPlainText(QString("(%1 bookmarks selected)").arg(selected.size()));
    QStringList urls;
    for (const QModelIndex &idx : selected) {
      if (const BookmarkEntry *e = m_model->entryAt(idx.row()))
        urls.append(e->url);
    }
    m_detailUrl->setPlainText(urls.join("\n"));
    m_detailFolder->clear();
    m_detailDateAdded->clear();
    m_openBtn->setText(QString("Open %1 URLs (Enter)").arg(selected.size()));
    return;
  }

  const int row =
      !selected.isEmpty()
          ? selected.first().row()
          : (m_listView->currentIndex().isValid() ? m_listView->currentIndex().row() : -1);
  const BookmarkEntry *e = (row >= 0) ? m_model->entryAt(row) : nullptr;
  if (e) {
    m_detailTitle->setPlainText(e->title);
    m_detailUrl->setPlainText(e->url);
    m_detailFolder->setText(e->folderPath.isEmpty() ? "(Root)" : e->folderPath);
    m_detailDateAdded->setText(QDateTime::fromMSecsSinceEpoch(e->dateAdded)
                                   .toLocalTime()
                                   .toString("dd/MM/yyyy HH:mm:ss"));
  } else {
    m_detailTitle->clear();
    m_detailUrl->clear();
    m_detailFolder->clear();
    m_detailDateAdded->clear();
  }
  m_openBtn->setText("Open in Browser (Enter)");
}

void BookmarkViewerWidget::onSelectionChanged() {
  if (!QApplication::keyboardModifiers().testFlag(Qt::ShiftModifier)) {
    const QModelIndex cur = m_listView->currentIndex();
    if (cur.isValid()) {
      m_anchorRow = cur.row();
    }
  }
  updateDetails();
}

void BookmarkViewerWidget::openSelected() {
  QModelIndexList selected = m_listView->selectionModel()->selectedIndexes();
  if (selected.isEmpty()) {
    const QModelIndex cur = m_listView->currentIndex();
    if (cur.isValid()) {
      selected.append(cur);
    }
  }

  QStringList urlsToOpen;
  QSet<QString> seen;
  for (const QModelIndex &idx : selected) {
    if (!idx.isValid()) {
      continue;
    }
    const BookmarkEntry *entry = m_model->entryAt(idx.row());
    if (entry && !entry->url.isEmpty() && !seen.contains(entry->url)) {
      seen.insert(entry->url);
      urlsToOpen.append(entry->url);
    }
  }

  if (urlsToOpen.isEmpty()) {
    return;
  }

  QTimer::singleShot(80, this, [this, urlsToOpen]() {
    CommonUi::openUrlsInBrowser(urlsToOpen, m_config.browserCommand);
  });
}

void BookmarkViewerWidget::showContextMenu(const QPoint &pos) {
  const QModelIndex idx = m_listView->indexAt(pos);
  if (!idx.isValid()) {
    return;
  }
  const BookmarkEntry *entry = m_model->entryAt(idx.row());
  if (!entry) {
    return;
  }

  if (!m_listView->selectionModel()->isSelected(idx)) {
    m_listView->setCurrentIndex(idx);
    m_listView->selectionModel()->select(idx, QItemSelectionModel::ClearAndSelect |
                                                  QItemSelectionModel::Rows);
  }

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addCopyUrl(entry->url);
  menu.addCopyText(entry->title, QStringLiteral("Copy Title"));
  menu.addOpenInBrowser(entry->url, QStringLiteral("Open in Browser"), m_config.browserCommand);
  menu.addSeparator();
  if (entry->id.startsWith(QStringLiteral("pending:"))) {
    const QString operationId = entry->id.mid(QStringLiteral("pending:").size());
    const QList<BookmarkOutbox::Entry> operations =
        m_service ? m_service->operations() : QList<BookmarkOutbox::Entry>{};
    const auto operation = std::find_if(
        operations.cbegin(), operations.cend(), [&operationId](const BookmarkOutbox::Entry &candidate) {
          return candidate.operation.operationId == operationId;
        });
    const BookmarkBridge::Status status =
        operation != operations.cend()
            ? operation->status
            : BookmarkBridge::Status::NeedsReview;
    if (status == BookmarkBridge::Status::Pending) {
      menu.addAction(QStringLiteral("Cancel queued creation"), [this, operationId]() {
        QString error;
        if (!m_service || !m_service->cancelUnsent(operationId, &error))
          CommonUi::showWarning(this, QStringLiteral("Creation not cancelled"), error);
      });
    } else if (status == BookmarkBridge::Status::RetryableFailure) {
      menu.addAction(QStringLiteral("Retry bookmark creation"), [this, operationId]() {
        QString error;
        if (!m_service || !m_service->retry(operationId, &error))
          CommonUi::showWarning(this, QStringLiteral("Creation not retried"), error);
      });
    } else if (status != BookmarkBridge::Status::Applied &&
               status != BookmarkBridge::Status::AppliedMissing &&
               status != BookmarkBridge::Status::NotFound &&
               status != BookmarkBridge::Status::Cancelled &&
               status != BookmarkBridge::Status::Applying) {
      menu.addAction(QStringLiteral("Dismiss unresolved creation record"),
                     [this, operationId]() {
                       QString error;
                       if (!m_service || !m_service->dismissUnresolved(operationId, &error))
                         CommonUi::showWarning(this, QStringLiteral("Record not dismissed"), error);
                     });
    } else {
      QAction *inFlight = menu.addAction(QStringLiteral("Creation is already dispatched"), []() {});
      inFlight->setEnabled(false);
    }
  } else {
    if (canDeleteBookmark(*entry)) {
      menu.addAction(QStringLiteral("Delete Bookmark"), [this]() { deleteSelected(); },
                     QKeySequence(QKeySequence::Delete));
    } else {
      QAction *unavailable =
          menu.addAction(QStringLiteral("Deletion unavailable for this bookmark"), []() {});
      unavailable->setEnabled(false);
    }
  }
  menu.exec(m_listView->viewport()->mapToGlobal(pos));
}

bool BookmarkViewerWidget::eventFilter(QObject *obj, QEvent *event) {
  if (obj == m_listView && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->matches(QKeySequence::SelectAll)) {
      selectAllFiltered();
      return true;
    }
    if (keyEvent->matches(QKeySequence::Delete)) {
      deleteSelected();
      return true;
    }
  }
  return QWidget::eventFilter(obj, event);
}
