#include "library/posterreviewdialog.h"
#include <common-qt/ui.h>


#include <common-qt/widgets.h>

PosterReviewDialog::PosterReviewDialog(const QList<QPair<QString, QString>> &entries,
                                       std::function<void(const QString &id)> ignore,
                                       QWidget *parent)
    : QDialog(parent), m_ignore(std::move(ignore)) {
  for (const auto &entry : entries) {
    m_titles.insert(entry.first, entry.second);
    m_reviewIds.append(entry.first);
  }

  auto *layout = CommonUi::initDialog(this, QStringLiteral("Review book imports"), 560, 420);

  auto *note = new QLabel(
      QStringLiteral("These books were imported without a cover: no OpenLibrary result matched "
                     "closely enough to be trusted. Search for one and pick the right edition, or "
                     "ignore the import so the book is never offered again."),
      this);
  note->setWordWrap(true);
  CommonUi::setStyleVariant(note, CommonUi::StyleVariant::Muted);
  layout->addWidget(note);

  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("posterReviewList"));
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  layout->addWidget(m_list, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->addStretch(1);
  m_searchButton = new QPushButton(QStringLiteral("Search OpenLibrary…"), this);
  m_searchButton->setObjectName(QStringLiteral("posterReviewSearch"));
  m_searchButton->setDefault(true);
  m_searchButton->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_searchButton, CommonUi::StyleVariant::Success);
  m_ignoreButton = new QPushButton(QStringLiteral("Ignore book"), this);
  m_ignoreButton->setObjectName(QStringLiteral("posterReviewIgnore"));
  m_ignoreButton->setCursor(Qt::PointingHandCursor);
  m_ignoreButton->setToolTip(
      QStringLiteral("Stop offering this Kindle book and never import it again"));
  CommonUi::setStyleVariant(m_ignoreButton, CommonUi::StyleVariant::Muted);
  auto *close = new QPushButton(QStringLiteral("Close"), this);
  close->setObjectName(QStringLiteral("posterReviewClose"));
  close->setCursor(Qt::PointingHandCursor);
  buttonRow->addWidget(m_searchButton);
  buttonRow->addWidget(m_ignoreButton);
  buttonRow->addWidget(close);
  layout->addLayout(buttonRow);

  connect(close, &QPushButton::clicked, this, &QDialog::reject);
  connect(m_searchButton, &QPushButton::clicked, this, &PosterReviewDialog::searchSelected);
  connect(m_ignoreButton, &QPushButton::clicked, this, &PosterReviewDialog::ignoreSelected);
  connect(m_list, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *) { searchSelected(); });
  connect(m_list, &QListWidget::itemSelectionChanged, this, [this]() {
    const bool hasSelection = m_list->currentItem() != nullptr;
    m_searchButton->setEnabled(hasSelection);
    m_ignoreButton->setEnabled(hasSelection);
  });

  refresh();
}

void PosterReviewDialog::refresh() {
  const QString keep =
      m_list->currentItem() ? m_list->currentItem()->data(Qt::UserRole).toString() : QString();
  m_list->clear();
  const QStringList flagged = m_reviewIds;
  for (const QString &id : flagged) {
    auto *item = new QListWidgetItem(m_titles.value(id, id), m_list);
    item->setData(Qt::UserRole, id);
    // Ignoring is keyed by the item id, which is not otherwise visible.
    item->setToolTip(id);
    if (id == keep) {
      m_list->setCurrentItem(item);
    }
  }
  if (m_list->currentItem() == nullptr && m_list->count() > 0) {
    m_list->setCurrentRow(0);
  }
  m_searchButton->setEnabled(m_list->count() > 0);
  m_ignoreButton->setEnabled(m_list->currentItem() != nullptr);

  if (flagged.isEmpty()) {
    accept();
  }
}

void PosterReviewDialog::searchSelected() {
  QListWidgetItem *item = m_list->currentItem();
  if (!item) {
    return;
  }
  const QString id = item->data(Qt::UserRole).toString();
  m_reviewIds.removeAll(id);
  emit searchRequested(id);
  refresh();
}

void PosterReviewDialog::ignoreSelected() {
  QListWidgetItem *item = m_list->currentItem();
  if (!item) {
    return;
  }
  const QString id = item->data(Qt::UserRole).toString();
  // Two pieces of state keep the book away: the ignore list, which every later
  // Kindle import checks, and the review flag, which is what put it here.
  if (m_ignore) {
    m_ignore(id);
  }
  m_reviewIds.removeAll(id);
  refresh();
}
