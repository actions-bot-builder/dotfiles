#include "allchangescanvas.h"

#include "imagediffview.h"
#include "sidebyside_diff_view.h"

#include <common-qt/theme.h>
#include <common-qt/ui.h>

#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace {

constexpr int kRepositoryRowHeight = 32;
constexpr int kEstimatedFileRowHeight = 180;
constexpr int kErrorRowHeight = 64;

} // namespace

AllChangesCanvas::AllChangesCanvas(QScrollArea *scroll, DiffLookup lookup, DiffDemand demand,
                                   ImageDiffLookup imageLookup)
    : QWidget(scroll), m_scroll(scroll), m_diffLookup(std::move(lookup)),
      m_imageDiffLookup(std::move(imageLookup)), m_diffDemand(std::move(demand)) {
  setObjectName(QStringLiteral("allChangesCanvas"));
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
  connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, this,
          [this]() { refreshVisibleRows(); });
}

void AllChangesCanvas::setRows(QVector<AllChangesRow> rows) {
  const int scrollPosition = m_scroll->verticalScrollBar()->value();
  if (m_diffDemand) {
    m_diffDemand({});
  }
  clearMaterializedRows();
  m_rows = std::move(rows);
  m_rowHeights.clear();
  m_rowHeights.reserve(m_rows.size());
  for (const AllChangesRow &row : m_rows) {
    m_rowHeights.append(estimatedHeight(row));
  }
  rebuildRowPositions();
  m_scroll->verticalScrollBar()->setValue(scrollPosition);
  refreshVisibleRows();
}

void AllChangesCanvas::diffReady(const QString &identity) {
  for (int index = 0; index < m_rows.size(); ++index) {
    if (m_rows.at(index).kind != AllChangesRow::Kind::File ||
        m_rows.at(index).identity != identity) {
      continue;
    }
    auto found = m_materialized.find(index);
    if (found != m_materialized.end()) {
      delete found.value();
      m_materialized.erase(found);
    }
    refreshVisibleRows();
    return;
  }
}

void AllChangesCanvas::resizeEvent(QResizeEvent *event) {
  QWidget::resizeEvent(event);
  refreshVisibleRows();
}

void AllChangesCanvas::showEvent(QShowEvent *event) {
  QWidget::showEvent(event);
  refreshVisibleRows();
}

void AllChangesCanvas::hideEvent(QHideEvent *event) {
  if (m_diffDemand) {
    m_diffDemand({});
  }
  clearMaterializedRows();
  for (int index = 0; index < m_rows.size(); ++index) {
    m_rowHeights[index] = estimatedHeight(m_rows.at(index));
  }
  rebuildRowPositions();
  QWidget::hideEvent(event);
}

int AllChangesCanvas::estimatedHeight(const AllChangesRow &row) const {
  switch (row.kind) {
  case AllChangesRow::Kind::Repository:
    return kRepositoryRowHeight;
  case AllChangesRow::Kind::File:
    return kEstimatedFileRowHeight;
  case AllChangesRow::Kind::Error:
    return kErrorRowHeight;
  case AllChangesRow::Kind::Empty:
    return 40;
  }
  return kEstimatedFileRowHeight;
}

int AllChangesCanvas::rowIndexAt(int y) const {
  if (m_rows.isEmpty()) {
    return -1;
  }
  const auto position = std::upper_bound(m_rowTops.cbegin(), m_rowTops.cend(), y);
  return qBound(0, static_cast<int>(position - m_rowTops.cbegin()) - 1, m_rows.size() - 1);
}

void AllChangesCanvas::rebuildRowPositions() {
  m_rowTops.clear();
  m_rowTops.reserve(m_rowHeights.size() + 1);
  int totalHeight = 0;
  for (const int height : std::as_const(m_rowHeights)) {
    m_rowTops.append(totalHeight);
    totalHeight += height;
  }
  m_rowTops.append(totalHeight);
  m_totalHeight = totalHeight;
  setMinimumHeight(qMax(1, totalHeight));
}

void AllChangesCanvas::clearMaterializedRows() {
  for (QWidget *row : std::as_const(m_materialized)) {
    delete row;
  }
  m_materialized.clear();
}

QWidget *AllChangesCanvas::createRow(int index) {
  const AllChangesRow &entry = m_rows.at(index);
  auto *row = new QWidget(this);
  row->setObjectName(QStringLiteral("allChangesRow"));
  row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

  if (entry.kind == AllChangesRow::Kind::Repository) {
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(8);
    auto *repositoryLabel = new QLabel(entry.repositoryName, row);
    CommonUi::setTextStyle(repositoryLabel,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Md, true});
    repositoryLabel->setToolTip(entry.repositoryRoot);
    layout->addWidget(repositoryLabel, 1);
    auto *headLabel = new QLabel(QStringLiteral("HEAD"), row);
    auto *workingTreeLabel = new QLabel(QStringLiteral("Working tree"), row);
    CommonUi::setStyleVariant(headLabel, CommonUi::StyleVariant::Muted);
    CommonUi::setStyleVariant(workingTreeLabel, CommonUi::StyleVariant::Muted);
    layout->addWidget(headLabel, 1);
    layout->addWidget(workingTreeLabel, 1);
    return row;
  }

  if (entry.kind == AllChangesRow::Kind::Error || entry.kind == AllChangesRow::Kind::Empty) {
    auto *layout = new QVBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    auto *label = new QLabel(entry.message, row);
    label->setWordWrap(true);
    CommonUi::setStyleVariant(label, CommonUi::StyleVariant::Muted);
    layout->addWidget(label);
    return row;
  }

  auto *layout = new QVBoxLayout(row);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(6);
  auto *headerRow = new QHBoxLayout();
  headerRow->setContentsMargins(0, 0, 0, 0);
  headerRow->setSpacing(6);
  auto *fileLabel = new QLabel(entry.repositoryName + QLatin1Char('/') + entry.item.filePath, row);
  fileLabel->setObjectName(QStringLiteral("allChangeFilePath"));
  fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  CommonUi::setTextStyle(fileLabel, CommonUi::TextStyles::Section);
  headerRow->addWidget(fileLabel, 1);
  if (m_editHandler) {
    auto *editButton = new QPushButton(QStringLiteral("Edit"), row);
    editButton->setObjectName(QStringLiteral("editChangeFileBtn"));
    editButton->setToolTip(QStringLiteral("Edit this file (Ctrl+S saves)"));
    editButton->setCursor(Qt::PointingHandCursor);
    CommonUi::setStyleVariant(editButton, CommonUi::StyleVariant::Muted);
    const AllChangesRow entryCopy = entry;
    connect(editButton, &QPushButton::clicked, row,
            [this, entryCopy]() {
              if (m_editHandler) {
                m_editHandler(entryCopy);
              }
            });
    headerRow->addWidget(editButton, 0, Qt::AlignVCenter);
  }
  layout->addLayout(headerRow);

  if (GitQuery::isImageFile(entry.item.filePath)) {
    ImageDiffLoadResult loaded;
    if (m_imageDiffLookup && m_imageDiffLookup(entry.identity, &loaded)) {
      auto *imageDiff = new ImageDiffView(row);
      imageDiff->setStackedPresentation(true);
      const QString filePath =
          loaded.filePath.isEmpty() ? entry.item.filePath : loaded.filePath;
      if (!loaded.error.isEmpty()) {
        imageDiff->setImageDiffError(filePath, loaded.error);
      } else {
        imageDiff->setImageDiffData(loaded.data, loaded.oldLabel, loaded.newLabel, filePath);
      }
      layout->addWidget(imageDiff);
    } else {
      auto *loadingLabel = new QLabel(QStringLiteral("Loading image…"), row);
      CommonUi::setStyleVariant(loadingLabel, CommonUi::StyleVariant::Muted);
      layout->addWidget(loadingLabel);
    }
    return row;
  }

  QString diff;
  QString error;
  if (m_diffLookup(entry.identity, &diff, &error)) {
    if (!error.isEmpty()) {
      auto *errorLabel = new QLabel(
          QStringLiteral("Error retrieving working-tree diff: %1").arg(error), row);
      errorLabel->setWordWrap(true);
      CommonUi::setStyleVariant(errorLabel, CommonUi::StyleVariant::Muted);
      layout->addWidget(errorLabel);
    } else {
      auto *fileDiff = new SideBySideDiffView(row);
      fileDiff->setStackedPresentation(true);
      fileDiff->setDiff(diff, entry.item.filePath);
      layout->addWidget(fileDiff);
    }
  } else {
    auto *loadingLabel = new QLabel(QStringLiteral("Loading diff…"), row);
    CommonUi::setStyleVariant(loadingLabel, CommonUi::StyleVariant::Muted);
    layout->addWidget(loadingLabel);
  }
  return row;
}

int AllChangesCanvas::measuredHeight(int index, QWidget *row) const {
  const AllChangesRow &entry = m_rows.at(index);
  if (entry.kind == AllChangesRow::Kind::Repository) {
    return kRepositoryRowHeight;
  }
  if (entry.kind == AllChangesRow::Kind::File) {
    if (const auto *imageDiff = row->findChild<ImageDiffView *>()) {
      const auto *label = row->findChild<QLabel *>(QStringLiteral("allChangeFilePath"));
      const int labelHeight = label ? label->sizeHint().height() : 0;
      // Stacked rows fix the image view height; its layout sizeHint can be
      // taller for a large image and would leave a blank gap under the view.
      const int imageHeight = imageDiff->minimumHeight() == imageDiff->maximumHeight()
                                  ? imageDiff->maximumHeight()
                                  : imageDiff->sizeHint().height();
      return qMax(48, labelHeight + 6 + imageHeight);
    }
    if (!row->findChild<SideBySideDiffView *>()) {
      return kEstimatedFileRowHeight;
    }
    const auto *label = row->findChild<QLabel *>(QStringLiteral("allChangeFilePath"));
    const auto *diff = row->findChild<SideBySideDiffView *>();
    return qMax(48, label->sizeHint().height() + 6 + diff->maximumHeight());
  }
  return estimatedHeight(entry);
}

void AllChangesCanvas::refreshVisibleRows() {
  if (m_refreshingRows) {
    m_refreshAgain = true;
    return;
  }
  m_refreshingRows = true;
  do {
    m_refreshAgain = false;
    refreshVisibleRowsOnce();
  } while (m_refreshAgain);
  m_refreshingRows = false;
}

void AllChangesCanvas::refreshVisibleRowsOnce() {
  if (!isVisible() || m_rows.isEmpty() || m_totalHeight <= 0) {
    return;
  }
  const int viewportHeight = m_scroll->viewport()->height();
  if (viewportHeight <= 0) {
    return;
  }

  const int scrollPosition = m_scroll->verticalScrollBar()->value();
  const int margin = viewportHeight;
  const int first = rowIndexAt(qMax(0, scrollPosition - margin));
  const int last = rowIndexAt(qMin(m_totalHeight - 1,
                                   scrollPosition + viewportHeight + margin));
  if (first < 0 || last < first) {
    return;
  }

  const int anchor = rowIndexAt(scrollPosition);
  const int anchorOffset = anchor >= 0 ? scrollPosition - m_rowTops.at(anchor) : 0;
  bool heightsChanged = false;
  bool changedAboveAnchor = false;
  for (auto it = m_materialized.begin(); it != m_materialized.end();) {
    if (it.key() < first || it.key() > last) {
      delete it.value();
      it = m_materialized.erase(it);
    } else {
      ++it;
    }
  }

  for (int index = first; index <= last; ++index) {
    QWidget *row = m_materialized.value(index, nullptr);
    if (!row) {
      row = createRow(index);
      m_materialized.insert(index, row);
      const int height = measuredHeight(index, row);
      if (height != m_rowHeights.at(index)) {
        m_rowHeights[index] = height;
        heightsChanged = true;
        changedAboveAnchor = changedAboveAnchor || index < anchor;
      }
    }
  }

  if (heightsChanged) {
    rebuildRowPositions();
    if (changedAboveAnchor && anchor >= 0) {
      m_scroll->verticalScrollBar()->setValue(m_rowTops.at(anchor) + anchorOffset);
    }
  }
  for (auto it = m_materialized.cbegin(); it != m_materialized.cend(); ++it) {
    it.value()->setGeometry(0, m_rowTops.at(it.key()), width(), m_rowHeights.at(it.key()));
    it.value()->show();
  }

  QVector<AllChangesDiffRequest> requested;
  requested.reserve(last - first + 1);
  for (int index = first; index <= last; ++index) {
    const AllChangesRow &entry = m_rows.at(index);
    if (entry.kind != AllChangesRow::Kind::File || !m_materialized.contains(index)) {
      continue;
    }
    if (m_materialized.value(index)->findChild<ImageDiffView *>()) {
      continue;
    }
    if (GitQuery::isImageFile(entry.item.filePath)) {
      if (!m_imageDiffLookup) {
        continue;
      }
      ImageDiffLoadResult loaded;
      if (m_imageDiffLookup(entry.identity, &loaded)) {
        continue;
      }
      requested.append({entry.repositoryRoot, entry.item, entry.identity, entry.scope});
      continue;
    }
    QString diff;
    QString error;
    if (!m_diffLookup(entry.identity, &diff, &error)) {
      requested.append({entry.repositoryRoot, entry.item, entry.identity, entry.scope});
    }
  }
  if (m_diffDemand) {
    m_diffDemand(requested);
  }
}
