#include <common-qt/table_widget.h>

#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QModelIndex>
#include <QMouseEvent>

#include <utility>

namespace CommonUi {

void paintDropPhantom(QWidget *viewport, const QRect &rect, const QString &text) {
  if (!rect.isValid()) {
    return;
  }
  QPainter painter(viewport);
  painter.setRenderHint(QPainter::Antialiasing, false);

  // A translucent accent wash marks the empty slot without hiding the row
  // preview underneath it; the ink and fill come from the theme.
  QColor phantomFill = themeColor(ColorRole::Accent);
  phantomFill.setAlpha(230);
  painter.fillRect(rect, phantomFill);

  QPen pen(themeColor(ColorRole::Accent), 1.5, Qt::DashLine);
  pen.setDashPattern({5, 3});
  painter.setPen(pen);
  painter.setBrush(Qt::NoBrush);
  painter.drawRect(rect.adjusted(0, 0, -1, -1));

  if (!text.isEmpty()) {
    painter.setPen(themeColor(ColorRole::PrimaryText));
    QFont font = painter.font();
    font.setItalic(true);
    painter.setFont(font);
    const QRect textRect = rect.adjusted(8, 0, -8, 0);
    const QString elided = painter.fontMetrics().elidedText(text, Qt::ElideRight, textRect.width());
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
  }
}

QStringList reorderPathsFrom(const QMimeData *mimeData, const QString &mimeType) {
  if (!mimeData || !mimeData->hasFormat(mimeType)) {
    return {};
  }
  const QString payload = QString::fromUtf8(mimeData->data(mimeType));
  QStringList paths;
  for (const QString &line : payload.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
    const QString path = line.trimmed();
    if (!path.isEmpty()) {
      paths.append(path);
    }
  }
  return paths;
}

QString encodeReorderPaths(const QStringList &paths) {
  return paths.join(QLatin1Char('\n'));
}

QStringList localFilePathsFromMime(const QMimeData *mimeData) {
  QStringList paths;
  if (!mimeData || !mimeData->hasUrls()) {
    return paths;
  }
  for (const QUrl &url : mimeData->urls()) {
    if (url.isLocalFile()) {
      paths.append(url.toLocalFile());
    }
  }
  return paths;
}

int tableDropGapAt(QTableView *view, const QPoint &position) {
  int gap = view->model() ? view->model()->rowCount() : 0;
  const QModelIndex target = view->indexAt(position);
  if (target.isValid()) {
    gap = target.row();
    if (position.y() > view->visualRect(target).center().y()) {
      ++gap;
    }
  }
  return gap;
}

QRect tableDropPhantomRect(QTableView *view, int gap) {
  const int rows = view->model() ? view->model()->rowCount() : 0;
  int rowHeight = view->verticalHeader()->defaultSectionSize();
  if (rowHeight <= 0) {
    rowHeight = 20;
  }
  if (gap >= 0 && gap < rows) {
    rowHeight = view->visualRect(view->model()->index(gap, 0)).height();
  }

  int targetY = 0;
  if (gap < rows) {
    targetY = view->visualRect(view->model()->index(gap, 0)).top();
  } else if (rows > 0) {
    targetY = view->visualRect(view->model()->index(rows - 1, 0)).bottom() + 1;
  }
  return QRect(1, targetY, view->viewport()->width() - 2, rowHeight);
}

void TableWidget::startDrag(Qt::DropActions supportedActions) {
  if (m_pathReordering) {
    // The caller may need to restore its stored order before the rows mean
    // anything, so the paths are read only after it has had the chance. The
    // selection model keeps the selected *items* across a proxy sort; the row
    // numbers do not, so they must be re-read.
    emit reorderStarted();

    QList<int> rows;
    for (const QModelIndex &index : selectionModel()->selectedRows()) {
      rows.append(index.row());
    }
    std::sort(rows.begin(), rows.end());

    const bool contiguous =
        rows.isEmpty() || rows.last() - rows.first() + 1 == rows.size();
    if (rows.isEmpty() || !contiguous) {
      return;
    }

    QStringList paths;
    for (int row : rows) {
      const QString path = rowPath(row);
      if (!path.isEmpty()) {
        paths.append(path);
      }
    }
    if (paths.isEmpty()) {
      return;
    }

    auto *mime = new QMimeData;
    mime->setData(m_pathMimeType, encodeReorderPaths(paths).toUtf8());
    auto *drag = new QDrag(this);
    drag->setMimeData(mime);
    drag->exec(Qt::MoveAction);
    clearDropPhantom();
    return;
  }

  if (!m_rowReordering) {
    QTableWidget::startDrag(supportedActions);
    return;
  }
  const int row = currentRow();
  if (row < 0) {
    return;
  }
  auto *mime = new QMimeData;
  mime->setData(m_rowMimeType, QByteArray::number(row));
  auto *drag = new QDrag(this);
  drag->setMimeData(mime);
  drag->exec(Qt::MoveAction);
  clearDropPhantom();
}

void TableWidget::dragEnterEvent(QDragEnterEvent *event) {
  if (dragHasPaths(event->mimeData()) ||
      (m_rowReordering && event->mimeData()->hasFormat(m_rowMimeType))) {
    event->setDropAction(Qt::MoveAction);
    event->accept();
    updateDropPhantom(event->position().toPoint(), event->mimeData());
    return;
  }
  if (m_externalDrops && !localFilePathsFromMime(event->mimeData()).isEmpty()) {
    event->acceptProposedAction();
    return;
  }
  QTableWidget::dragEnterEvent(event);
}

void TableWidget::dragMoveEvent(QDragMoveEvent *event) {
  if (dragHasPaths(event->mimeData()) ||
      (m_rowReordering && event->mimeData()->hasFormat(m_rowMimeType))) {
    event->setDropAction(Qt::MoveAction);
    event->accept();
    updateDropPhantom(event->position().toPoint(), event->mimeData());
    return;
  }
  if (m_externalDrops && !localFilePathsFromMime(event->mimeData()).isEmpty()) {
    event->acceptProposedAction();
    return;
  }
  clearDropPhantom();
  QTableWidget::dragMoveEvent(event);
}

void TableWidget::dragLeaveEvent(QDragLeaveEvent *event) {
  clearDropPhantom();
  QTableWidget::dragLeaveEvent(event);
}

int TableWidget::dropGapAt(const QPoint &position) const {
  int gap = rowCount();
  const QModelIndex target = indexAt(position);
  if (target.isValid()) {
    gap = target.row();
    if (position.y() > visualRect(target).center().y()) {
      ++gap;
    }
  }
  return gap;
}

void TableWidget::updateDropPhantom(const QPoint &position, const QMimeData *mimeData) {
  const int gap = dropGapAt(position);

  int rowHeight = verticalHeader()->defaultSectionSize();
  if (rowHeight <= 0) {
    rowHeight = 20;
  }
  const QModelIndex target = indexAt(position);
  if (target.isValid()) {
    rowHeight = visualRect(target).height();
  }

  int targetY = 0;
  if (gap < rowCount()) {
    targetY = visualRect(model()->index(gap, 0)).top();
  } else if (rowCount() > 0) {
    targetY = visualRect(model()->index(rowCount() - 1, 0)).bottom() + 1;
  }

  const QRect newRect(1, targetY, viewport()->width() - 2, rowHeight);
  if (m_showDropPhantom && m_dropPhantomRect == newRect) {
    return;
  }
  m_showDropPhantom = true;
  m_dropPhantomRect = newRect;

  m_dropPhantomText.clear();
  if (m_pathReordering) {
    const QStringList paths = reorderPathsFrom(mimeData, m_pathMimeType);
    if (!paths.isEmpty()) {
      const QString first = rowTitle(paths.first());
      m_dropPhantomText = paths.size() == 1
                              ? first
                              : QStringLiteral("%1 (+%2 more)").arg(first).arg(paths.size() - 1);
    }
  } else {
    bool ok = false;
    const int source = mimeData->data(m_rowMimeType).toInt(&ok);
    if (ok && source >= 0 && source < rowCount()) {
      const int textColumn = (m_flexColumn >= 0 && m_flexColumn < columnCount()) ? m_flexColumn : 0;
      if (const QTableWidgetItem *cell = item(source, textColumn)) {
        m_dropPhantomText = cell->text();
      }
    }
  }
  viewport()->update();
}

void TableWidget::clearDropPhantom() {
  if (m_showDropPhantom) {
    m_showDropPhantom = false;
    m_dropPhantomRect = QRect();
    m_dropPhantomText.clear();
    viewport()->update();
  }
}

void TableWidget::dropEvent(QDropEvent *event) {
  clearDropPhantom();

  if (dragHasPaths(event->mimeData())) {
    const QStringList paths = reorderPathsFrom(event->mimeData(), m_pathMimeType);
    const QPoint position = event->position().toPoint();
    const QModelIndex target = indexAt(position);
    const int gap = tableDropGapAt(this, position);
    const bool beforeDestination =
        !target.isValid() || position.y() <= visualRect(target).center().y();

    // The anchor is the nearest row outside the dragged block.
    QString destinationPath;
    for (int row = beforeDestination ? gap : gap - 1; row >= 0 && row < rowCount();
         row += beforeDestination ? 1 : -1) {
      const QString path = rowPath(row);
      if (!path.isEmpty() && !paths.contains(path)) {
        destinationPath = path;
        break;
      }
    }

    event->setDropAction(Qt::MoveAction);
    event->accept();
    emit reorderDropped(paths, destinationPath, beforeDestination);
    return;
  }

  const QStringList files = m_externalDrops ? localFilePathsFromMime(event->mimeData())
                                            : QStringList();
  if (!files.isEmpty()) {
    event->acceptProposedAction();
    emit filesDropped(files);
    return;
  }

  if (!m_rowReordering || !event->mimeData()->hasFormat(m_rowMimeType)) {
    QTableWidget::dropEvent(event);
    return;
  }
  bool ok = false;
  const int source = event->mimeData()->data(m_rowMimeType).toInt(&ok);
  if (!ok || source < 0 || source >= rowCount()) {
    event->ignore();
    return;
  }

  const int gap = dropGapAt(event->position().toPoint());
  // The dragged row is gone before the insert, so a gap below it shifts up.
  const int destination = gap > source ? gap - 1 : gap;
  event->setDropAction(Qt::MoveAction);
  event->accept();
  if (destination != source) {
    emit rowReordered(source, destination);
  }
}

} // namespace CommonUi
