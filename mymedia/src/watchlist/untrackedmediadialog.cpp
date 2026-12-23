#include "watchlist/untrackedmediadialog.h"
#include "watchlist/watchlistclient.h"

#include "core/styles.h"
#include <common-qt/media_filename_parser.h>

#include <common-qt/theme.h>

#include <common-qt/widgets.h>

UntrackedMediaDialog::UntrackedMediaDialog(WatchlistClient *workspace,
                                           const QStringList &ignoredPaths, QWidget *parent)
    : QDialog(parent), m_client(workspace), m_ignored(ignoredPaths) {
  setObjectName("untrackedMediaDialog");
  setWindowTitle(tr("Untracked media"));
  setMinimumSize(620, 460);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 10, 12, 10);
  layout->setSpacing(8);

  m_summary = new QLabel(this);
  m_summary->setObjectName("untrackedMediaSummary");
  m_summary->setWordWrap(true);
  layout->addWidget(m_summary);

  m_list = new QListWidget(this);
  m_list->setObjectName("untrackedMediaList");
  m_list->setAlternatingRowColors(false);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  connect(m_list, &QListWidget::currentRowChanged, this, [this](int) { updateButtons(); });
  connect(m_list, &QListWidget::itemDoubleClicked, this, &UntrackedMediaDialog::addCurrent);
  layout->addWidget(m_list, 1);

  auto *hint =
      new QLabel(tr("Add opens the same dialog as Ctrl+N, prefilled with the folder name."), this);
  CommonUi::setStyleVariant(hint, CommonUi::StyleVariant::Hint);
  layout->addWidget(hint);

  auto *buttons = new QHBoxLayout();
  buttons->setSpacing(6);
  m_addButton = new QPushButton(tr("Add TV show/movie"), this);
  m_addButton->setObjectName("untrackedMediaAdd");
  m_addButton->setToolTip(tr("Open the add dialog for the selected folder"));
  CommonUi::setStyleVariant(m_addButton, CommonUi::StyleVariant::Accent);
  connect(m_addButton, &QPushButton::clicked, this, &UntrackedMediaDialog::addCurrent);
  buttons->addWidget(m_addButton);
  buttons->addStretch(1);

  m_ignoreButton = new QPushButton(tr("Ignore"), this);
  m_ignoreButton->setObjectName("untrackedMediaIgnore");
  m_ignoreButton->setToolTip(tr("Stop reporting the selected folder as untracked"));
  connect(m_ignoreButton, &QPushButton::clicked, this, &UntrackedMediaDialog::ignoreCurrent);
  buttons->addWidget(m_ignoreButton);

  auto *closeButton = new QPushButton(tr("Close"), this);
  closeButton->setObjectName("untrackedMediaClose");
  connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
  buttons->addWidget(closeButton);
  layout->addLayout(buttons);

  m_refreshTimer = new QTimer(this);
  m_refreshTimer->setSingleShot(true);
  m_refreshTimer->setInterval(150);
  connect(m_refreshTimer, &QTimer::timeout, this, &UntrackedMediaDialog::refresh);
  if (m_client) {
    connect(m_client, &WatchlistClient::showsLoaded, this,
            [this]() { m_refreshTimer->start(); });
  }

  refresh();
}

void UntrackedMediaDialog::setAddHandler(AddRequest handler) {
  m_addHandler = std::move(handler);
}

UntrackedMediaEntry UntrackedMediaDialog::currentEntry() const {
  const int row = m_list ? m_list->currentRow() : -1;
  if (row < 0 || row >= m_entries.size()) {
    return {};
  }
  return m_entries.at(row);
}

void UntrackedMediaDialog::refresh() {
  const quint64 request = ++m_request;
  if (!m_client) {
    return;
  }
  QPointer<UntrackedMediaDialog> self(this);
  m_client->fetchUntrackedMedia([self, request](bool ok, const QList<UntrackedMediaEntry> &entries) {
    if (!self || self->m_request != request) {
      return;
    }
    if (ok) {
      self->applyEntries(entries);
    } else {
      self->m_summary->setText(tr("Could not refresh untracked media from watchlistd."));
    }
  });
}

void UntrackedMediaDialog::applyEntries(const QList<UntrackedMediaEntry> &entries) {
  const QString keep = currentEntry().path;
  m_entries = entries;

  m_list->clear();
  int restoreRow = -1;
  for (const UntrackedMediaEntry &entry : std::as_const(m_entries)) {
    auto *item = new QListWidgetItem(entry.isFile ? entry.name : entry.name + QLatin1Char('/'));
    item->setData(Qt::UserRole, entry.path);
    item->setData(Qt::UserRole + 1, entry.name);
    item->setToolTip(entry.path);
    m_list->addItem(item);
    if (entry.path == keep) {
      restoreRow = m_list->count() - 1;
    }
  }

  if (m_entries.isEmpty()) {
    m_summary->setText(tr("Nothing untracked: every media folder under the marked roots is in the "
                          "watchlist."));
  } else if (m_entries.size() == 1) {
    m_summary->setText(tr("1 media item under the marked roots is not in the watchlist."));
  } else {
    m_summary->setText(tr("%1 media items under the marked roots are not in the watchlist.")
                           .arg(m_entries.size()));
  }
  if (!m_entries.isEmpty()) {
    m_list->setCurrentRow(restoreRow >= 0 ? restoreRow : 0);
  }
  updateButtons();
}

void UntrackedMediaDialog::ignoreCurrent() {
  const UntrackedMediaEntry entry = currentEntry();
  if (entry.path.isEmpty() || m_ignored.contains(entry.path)) {
    return;
  }
  m_ignored.append(entry.path);
  emit ignoredPathsChanged(m_ignored);
  QList<UntrackedMediaEntry> remaining = m_entries;
  remaining.removeAt(m_list->currentRow());
  applyEntries(remaining);
  refresh();
}

void UntrackedMediaDialog::addCurrent() {
  const UntrackedMediaEntry entry = currentEntry();
  if (entry.path.isEmpty()) {
    return;
  }
  const QString name = entry.isFile ? QFileInfo(entry.name).completeBaseName() : entry.name;
  if (m_addHandler) {
    m_addHandler(CommonUi::MediaFilenameParser::cleanTitle(name));
  }
  refresh();
}

void UntrackedMediaDialog::updateButtons() {
  const bool hasEntry = !currentEntry().path.isEmpty();
  if (m_addButton) {
    m_addButton->setEnabled(hasEntry);
  }
  if (m_ignoreButton) {
    m_ignoreButton->setEnabled(hasEntry);
    m_ignoreButton->setText(currentEntry().isFile ? tr("Ignore file") : tr("Ignore folder"));
  }
}

void UntrackedMediaDialog::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    addCurrent();
    return;
  }
  QDialog::keyPressEvent(event);
}
