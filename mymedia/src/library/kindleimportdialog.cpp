#include "library/kindleimportdialog.h"


#include <common-qt/theme.h>

#include <common-qt/widgets.h>

namespace {

QString progressText(const KindleBook &book) {
  if (!book.hasProgress) {
    return QStringLiteral("unread");
  }
  const QString percent = QString::number(book.percent * 100.0, 'f', book.percent >= 0.995 ? 0 : 1);
  if (book.pages > 0) {
    return QStringLiteral("%1% (%2/%3 pages)").arg(percent).arg(book.progress).arg(book.pages);
  }
  return QStringLiteral("%1%").arg(percent);
}

QString rowText(const KindleBook &book, bool alreadyTracked, bool ignored) {
  QString text = book.title;
  if (!book.creator.isEmpty()) {
    text += QStringLiteral("  —  %1").arg(book.creator);
  }
  text += QStringLiteral("\n%1").arg(progressText(book));
  if (book.finished) {
    text += QStringLiteral("  •  finished");
  }
  if (!book.lastRead.isEmpty()) {
    text += QStringLiteral("  •  %1").arg(book.lastRead);
  }
  if (alreadyTracked) {
    text += QStringLiteral("  •  updates the existing item");
  }
  if (ignored) {
    text += QStringLiteral("  •  ignored, never imported");
  }
  return text;
}

}
KindleImportDialog::KindleImportDialog(const KindleLibrary::Connection &connection,
                                       KindleLibrary *library, const QSet<QString> &existingIds,
                                       const QSet<QString> &ignoredIds,
                                       std::function<void(const QString &id, bool ignored)> setIgnored,
                                       QWidget *parent)
    : QDialog(parent), m_connection(connection), m_library(library), m_existingIds(existingIds),
      m_ignoredIds(ignoredIds), m_setIgnored(std::move(setIgnored)) {
  qRegisterMetaType<KindleBook>("KindleBook");
  setWindowTitle(QStringLiteral("Import Books from Kindle"));
  resize(760, 560);
  setupUi(connection);
  startFetch();
}

void KindleImportDialog::setupUi(const KindleLibrary::Connection &connection) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(14, 14, 14, 14);
  layout->setSpacing(10);

  auto *header = new QLabel(this);
  header->setObjectName(QStringLiteral("kindleImportHeader"));
  header->setTextFormat(Qt::PlainText);
  header->setText(QStringLiteral("Kindle at %1@%2, port %3, %4")
                      .arg(connection.user, connection.host)
                      .arg(connection.port)
                      .arg(connection.documentsDir));
  CommonUi::setStyleVariant(header, CommonUi::StyleVariant::Header);
  layout->addWidget(header);

  m_statusLabel = new QLabel(QStringLiteral("Reading the Kindle…"), this);
  m_statusLabel->setObjectName(QStringLiteral("kindleImportStatus"));
  m_statusLabel->setWordWrap(true);
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Muted);
  layout->addWidget(m_statusLabel);

  m_filterEdit = new QLineEdit(this);
  m_filterEdit->setObjectName(QStringLiteral("kindleImportFilter"));
  m_filterEdit->setPlaceholderText(QStringLiteral("Filter by title, author or file name…"));
  m_filterEdit->setClearButtonEnabled(true);
  layout->addWidget(m_filterEdit);

  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("kindleImportList"));
  m_list->setSelectionMode(QAbstractItemView::NoSelection);
  m_list->setUniformItemSizes(false);
  m_list->setContextMenuPolicy(Qt::CustomContextMenu);
  layout->addWidget(m_list, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(6);
  m_selectAllButton = new QPushButton(QStringLiteral("Select all"), this);
  m_selectAllButton->setObjectName(QStringLiteral("kindleImportSelectAll"));
  m_selectNoneButton = new QPushButton(QStringLiteral("Select none"), this);
  m_selectNoneButton->setObjectName(QStringLiteral("kindleImportSelectNone"));
  for (QPushButton *button : {m_selectAllButton, m_selectNoneButton}) {
    button->setCursor(Qt::PointingHandCursor);
    CommonUi::setStyleVariant(button, CommonUi::StyleVariant::Muted);
    buttonRow->addWidget(button);
  }
  buttonRow->addStretch(1);

  m_retryButton = new QPushButton(QStringLiteral("Retry"), this);
  m_retryButton->setObjectName(QStringLiteral("kindleImportRetry"));
  m_retryButton->setCursor(Qt::PointingHandCursor);
  m_retryButton->hide();
  buttonRow->addWidget(m_retryButton);

  auto *closeButton = new QPushButton(QStringLiteral("Close"), this);
  closeButton->setObjectName(QStringLiteral("kindleImportClose"));
  closeButton->setCursor(Qt::PointingHandCursor);
  buttonRow->addWidget(closeButton);

  m_importButton = new QPushButton(QStringLiteral("Import selected"), this);
  m_importButton->setObjectName(QStringLiteral("kindleImportSelected"));
  m_importButton->setCursor(Qt::PointingHandCursor);
  m_importButton->setDefault(true);
  CommonUi::setStyleVariant(m_importButton, CommonUi::StyleVariant::Success);
  buttonRow->addWidget(m_importButton);
  layout->addLayout(buttonRow);

  connect(m_retryButton, &QPushButton::clicked, this, &KindleImportDialog::startFetch);
  connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
  connect(m_importButton, &QPushButton::clicked, this, &KindleImportDialog::importSelected);
  connect(m_selectAllButton, &QPushButton::clicked, this, [this]() {
    for (int row = 0; row < m_list->count(); ++row) {
      QListWidgetItem *item = m_list->item(row);
      // An ignored book was already said no to; "all" is the rest.
      if (!item->isHidden() && (item->flags() & Qt::ItemIsUserCheckable)) {
        item->setCheckState(Qt::Checked);
      }
    }
  });
  connect(m_selectNoneButton, &QPushButton::clicked, this, [this]() {
    for (int row = 0; row < m_list->count(); ++row) {
      m_list->item(row)->setCheckState(Qt::Unchecked);
    }
  });
  connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
    if (!m_populating) {
      const QString id = item->data(Qt::UserRole).toString();
      if (item->checkState() == Qt::Checked) {
        m_checkedIds.insert(id);
      } else {
        m_checkedIds.remove(id);
      }
    }
    refreshSelectionState();
  });
  connect(m_list, &QListWidget::customContextMenuRequested, this,
          &KindleImportDialog::showBookMenu);
  connect(m_filterEdit, &QLineEdit::textChanged, this, [this](const QString &) { populateList(); });

  refreshSelectionState();
}

void KindleImportDialog::startFetch() {
  m_loading = true;
  m_books.clear();
  m_checkedIds.clear();
  m_selectionReady = false;
  m_list->clear();
  m_retryButton->hide();
  m_filterEdit->setEnabled(false);
  m_selectAllButton->setEnabled(false);
  m_selectNoneButton->setEnabled(false);
  m_importButton->setEnabled(false);
  m_statusLabel->setText(QStringLiteral("Reading the Kindle…"));
  m_summary.clear();

  QPointer<KindleImportDialog> guard(this);
  m_library->fetch(
      m_connection, [guard](bool ok, const QList<KindleBook> &books, const QString &error) {
        if (!guard) {
          return;
        }
        guard->m_loading = false;
        if (!ok) {
          guard->reportError(error);
          return;
        }
        guard->m_books = books;
        guard->m_filterEdit->setEnabled(true);
        guard->m_selectAllButton->setEnabled(true);
        guard->m_selectNoneButton->setEnabled(true);
        guard->m_summary =
            books.isEmpty()
                ? QStringLiteral("No books were found in %1.").arg(guard->m_connection.documentsDir)
                : QStringLiteral("%1 books on the device, %2 with KOReader progress.")
                      .arg(books.size())
                      .arg(std::count_if(books.cbegin(), books.cend(),
                                         [](const KindleBook &book) { return book.hasProgress; }));
        guard->populateList();
      });
}

void KindleImportDialog::reportError(const QString &message) {
  m_filterEdit->setEnabled(false);
  m_selectAllButton->setEnabled(false);
  m_selectNoneButton->setEnabled(false);
  m_importButton->setEnabled(false);
  m_retryButton->show();
  m_statusLabel->setText(QStringLiteral("Could not read the Kindle: %1").arg(message));
}

void KindleImportDialog::populateList() {
  const QString filter = m_filterEdit->text().trimmed();
  if (!m_selectionReady) {
    for (const KindleBook &book : m_books) {
      if (!isBookIgnored(book.id)) {
        m_checkedIds.insert(book.id);
      }
    }
    m_selectionReady = true;
  }
  m_populating = true;
  m_list->clear();
  for (const KindleBook &book : m_books) {
    const bool ignored = isBookIgnored(book.id);
    const bool matches = filter.isEmpty() || book.title.contains(filter, Qt::CaseInsensitive) ||
                         book.creator.contains(filter, Qt::CaseInsensitive) ||
                         book.fileName.contains(filter, Qt::CaseInsensitive);
    auto *item =
        new QListWidgetItem(rowText(book, m_existingIds.contains(book.id), ignored), m_list);
    item->setData(Qt::UserRole, book.id);
    // Already tracked books start checked (that is how progress catches up);
    // an ignored book stays unchecked and non-checkable until un-ignored from
    // its context menu.
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(!ignored && m_checkedIds.contains(book.id) ? Qt::Checked : Qt::Unchecked);
    item->setHidden(!matches);
    if (ignored) {
      item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
      item->setForeground(CommonUi::themeColor(CommonUi::ColorRole::DimText));
    }
  }
  m_populating = false;
  refreshSelectionState();
}

bool KindleImportDialog::isBookIgnored(const QString &id) const {
  return m_ignoredIds.contains(id);
}

int KindleImportDialog::ignoredCount() const {
  int count = 0;
  for (const KindleBook &book : m_books) {
    if (isBookIgnored(book.id)) {
      ++count;
    }
  }
  return count;
}

void KindleImportDialog::setBookIgnored(const QString &id, bool ignored) {
  if (ignored) {
    m_ignoredIds.insert(id);
  } else {
    m_ignoredIds.remove(id);
  }
  if (m_setIgnored) {
    m_setIgnored(id, ignored);
  }
  if (ignored) {
    m_checkedIds.remove(id);
  } else {
    m_checkedIds.insert(id);
  }
  populateList();
}

void KindleImportDialog::showBookMenu(const QPoint &position) {
  QListWidgetItem *item = m_list->itemAt(position);
  if (!item) {
    return;
  }
  const QString id = item->data(Qt::UserRole).toString();
  const bool ignored = isBookIgnored(id);

  QMenu menu(this);
  QAction *toggle = menu.addAction(ignored ? QStringLiteral("Unignore this book")
                                           : QStringLiteral("Ignore this book from now on"));
  if (menu.exec(m_list->viewport()->mapToGlobal(position)) == toggle) {
    setBookIgnored(id, !ignored);
  }
}

int KindleImportDialog::selectedCount() const {
  int count = 0;
  for (int row = 0; row < m_list->count(); ++row) {
    const QListWidgetItem *item = m_list->item(row);
    if (!item->isHidden() && item->checkState() == Qt::Checked) {
      ++count;
    }
  }
  return count;
}

void KindleImportDialog::refreshSelectionState() {
  const int selected = selectedCount();
  m_importButton->setText(selected == 1 ? QStringLiteral("Import 1 book")
                                        : QStringLiteral("Import %1 books").arg(selected));
  m_importButton->setEnabled(!m_loading && selected > 0);

  // Ignored books stay listed so they can be un-ignored; the count is the
  // only hint that they are held back.
  if (!m_loading && !m_summary.isEmpty()) {
    const int ignored = ignoredCount();
    m_statusLabel->setText(
        ignored > 0 ? QStringLiteral("%1 · %2 ignored, never imported (right-click one to stop "
                                     "ignoring it)")
                          .arg(m_summary)
                          .arg(ignored)
                    : m_summary);
  }
}

void KindleImportDialog::importSelected() {
  QStringList ids;
  for (int row = 0; row < m_list->count(); ++row) {
    const QListWidgetItem *item = m_list->item(row);
    if (item->isHidden() || item->checkState() != Qt::Checked) {
      continue;
    }
    const QString id = item->data(Qt::UserRole).toString();
    if (!isBookIgnored(id)) {
      ids.append(id);
    }
  }
  for (const KindleBook &book : m_books) {
    if (ids.contains(book.id)) {
      emit importRequested(book);
    }
  }
  accept();
}
