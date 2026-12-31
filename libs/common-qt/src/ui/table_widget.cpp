#include <common-qt/table_widget.h>

#include <common-qt/clipboard.h>
#include <common-qt/column_persistence.h>
#include <common-qt/design_tokens.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QApplication>
#include <QChildEvent>
#include <QComboBox>
#include <QCursor>
#include <QGuiApplication>
#include <QHoverEvent>
#include <QDrag>
#include <QHeaderView>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainterPath>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>

#include <algorithm>
#include <limits>
#include <utility>

namespace CommonUi {

void paintRowHoverOverlay(QTableView *view, int row) {
  if (!view->model() || row < 0 || row >= view->model()->rowCount()) {
    return;
  }
  // Measured on the row, not on a cell: the first column may be hidden, and a
  // hidden column's visualRect is empty.
  const int top = view->rowViewportPosition(row);
  const int height = view->rowHeight(row);
  if (top < 0 || top >= view->viewport()->height()) {
    return;
  }
  QPainter painter(view->viewport());
  painter.fillRect(QRect(0, top, view->viewport()->width(), height), rowHoverColor());
}


namespace {

bool isClickEditableCell(const QTableWidget *table, const QList<int> &columns,
                         const QPoint &position) {
  if (!table) {
    return false;
  }
  const QModelIndex index = table->indexAt(position);
  if (!index.isValid()) {
    return false;
  }
  if (!columns.isEmpty() && !columns.contains(index.column())) {
    return false;
  }
  // Check the item directly: QTableWidget's model reports ItemIsEditable for
  // empty cells that have no item for editItem() to open.
  const QTableWidgetItem *item = table->item(index.row(), index.column());
  if (!item) {
    return false;
  }
  const Qt::ItemFlags flags = item->flags();
  return flags.testFlag(Qt::ItemIsEnabled) && flags.testFlag(Qt::ItemIsEditable);
}

class EditableCellCursorFilter final : public QObject {
public:
  EditableCellCursorFilter(QTableWidget *table, QList<int> columns)
      : QObject(table), m_table(table), m_columns(std::move(columns)) {
    setObjectName(QStringLiteral("commonUiEditableCellCursorFilter"));
  }

  void setColumns(const QList<int> &columns) { m_columns = columns; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    // Check the event type before touching m_table: events arrive during
    // teardown after the derived widget part has been destroyed.
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseMove && type != QEvent::HoverMove &&
        type != QEvent::Enter && type != QEvent::HoverEnter &&
        type != QEvent::Leave && type != QEvent::HoverLeave &&
        type != QEvent::Hide) {
      return false;
    }
    if (!m_table) {
      return false;
    }
    QWidget *viewport = m_table->viewport();
    if (!viewport || watched != viewport) {
      return false;
    }
    if (type == QEvent::Leave || type == QEvent::HoverLeave || type == QEvent::Hide) {
      resetCursor(viewport);
      return false;
    }

    std::optional<QPoint> position;
    if (type == QEvent::MouseMove) {
      position = static_cast<const QMouseEvent *>(event)->position().toPoint();
    } else if (type == QEvent::HoverMove) {
      position = static_cast<const QHoverEvent *>(event)->position().toPoint();
    } else if (QGuiApplication::platformName() != QLatin1String("offscreen")) {
      position = viewport->mapFromGlobal(QCursor::pos());
    }
    if (!position) {
      return false;
    }

    if (isClickEditableCell(m_table, m_columns, *position)) {
      if (!m_showingHand || viewport->cursor().shape() != Qt::PointingHandCursor) {
        viewport->setCursor(Qt::PointingHandCursor);
        m_showingHand = true;
      }
    } else {
      resetCursor(viewport);
    }
    return false;
  }

private:
  void resetCursor(QWidget *viewport) {
    if (m_showingHand) {
      viewport->unsetCursor();
      m_showingHand = false;
    }
  }

  QPointer<QTableWidget> m_table;
  QList<int> m_columns;
  bool m_showingHand = false;
};

EditableCellCursorFilter *findEditableCellCursorFilter(const QTableWidget *table) {
  if (!table) {
    return nullptr;
  }
  return static_cast<EditableCellCursorFilter *>(
      table->findChild<QObject *>(QStringLiteral("commonUiEditableCellCursorFilter"),
                                  Qt::FindDirectChildrenOnly));
}

bool hasEditableCellCursorFilter(const QTableWidget *table) {
  return findEditableCellCursorFilter(table) != nullptr;
}

struct HoverPreviewColumn {
  int column = -1;
  QRect rect;
  int naturalWidth = 0;
  bool expanded = false;
  bool skipPaint = false;
};

int textHorizontalInset(const QTableView *view, const QRect &cellRect, const QString &text,
                        const QFont &font, Qt::Alignment alignment) {
  QStyle *style = view->style() ? view->style() : QApplication::style();
  QStyleOptionViewItem option;
  option.initFrom(view);
  option.widget = view;
  option.rect = cellRect;
  option.font = font;
  option.features = QStyleOptionViewItem::HasDisplay;
  option.text = text;
  option.displayAlignment = alignment;
  const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &option, view);
  const int width = textRect.width() >= 0 ? textRect.width() : cellRect.width();
  return qMax(0, cellRect.width() - width);
}

bool rowHasHoverHighlight(const QTableView *view, int row) {
  if (!view || !view->model() || !view->selectionModel()) {
    return false;
  }
  const QModelIndex first = view->model()->index(row, 0);
  if (!first.isValid()) {
    return false;
  }
  if (const auto *table = qobject_cast<const TableWidget *>(view)) {
    return table->hoverRowHighlight();
  }
  return !view->selectionModel()->isSelected(first);
}

class RowHoverPreview final : public QWidget {
public:
  explicit RowHoverPreview(QTableView *view) : QWidget(view), m_view(view) {
    setObjectName(QStringLiteral("commonUiRowHoverPreview"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_NoSystemBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
  }

  void setContent(int row, const QList<HoverPreviewColumn> &columns, const QSize &size) {
    m_row = row;
    m_columns = columns;
    resize(size);
    update();
  }

  int row() const { return m_row; }

protected:
  void paintEvent(QPaintEvent *) override {
    QTableView *view = m_view;
    if (!view || !view->model() || m_row < 0 || m_row >= view->model()->rowCount()) {
      return;
    }
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    const qreal radius = scalePx(4);
    const QRectF bounds = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    const QColor surface = themeColor(ColorRole::Surface);
    paintInsetSurface(&painter, bounds, surface, radius);
    QPainterPath clip;
    clip.addRoundedRect(bounds, radius, radius);
    painter.save();
    painter.setClipPath(clip, Qt::IntersectClip);
    const bool rowSelected =
        view->selectionModel() && view->selectionModel()->isRowSelected(m_row, QModelIndex());
    const bool hoverHighlight = !rowSelected && rowHasHoverHighlight(view, m_row);
    const QColor selection = themeColor(ColorRole::Selection);
    if (rowSelected) {
      painter.fillRect(rect(), selection);
    } else if (hoverHighlight) {
      painter.fillRect(rect(), rowHoverColor());
    }
    const auto paintColumn = [&](const HoverPreviewColumn &column) {
      const QModelIndex index = view->model()->index(m_row, column.column);
      if (!index.isValid()) {
        return;
      }
      QStyleOptionViewItem option;
      option.initFrom(view);
      option.widget = view;
      option.rect = column.rect;
      const QVariant fontValue = index.data(Qt::FontRole);
      if (fontValue.canConvert<QFont>()) {
        option.font = fontValue.value<QFont>();
      }
      if (option.font.family().isEmpty()) {
        option.font = view->font();
      }
      option.text = index.data(Qt::DisplayRole).toString();
      option.textElideMode = Qt::ElideNone;
      const QVariant alignValue = index.data(Qt::TextAlignmentRole);
      option.displayAlignment =
          alignValue.isValid()
              ? static_cast<Qt::Alignment>(alignValue.toInt())
              : (Qt::AlignLeft | Qt::AlignVCenter);
      option.features = QStyleOptionViewItem::HasDisplay;
      if (index.data(Qt::DecorationRole).isValid()) {
        option.features |= QStyleOptionViewItem::HasDecoration;
      }
      option.state = QStyle::State_Enabled | QStyle::State_Active;
      const QVariant foreground = index.data(Qt::ForegroundRole);
      if (foreground.canConvert<QBrush>()) {
        const QBrush brush = foreground.value<QBrush>();
        option.palette.setBrush(QPalette::Text, brush);
        option.palette.setBrush(QPalette::WindowText, brush);
        option.palette.setBrush(QPalette::HighlightedText, brush);
      }
      if (view->selectionModel() && view->selectionModel()->isSelected(index)) {
        option.state |= QStyle::State_Selected;
      }
      QAbstractItemDelegate *delegate = view->itemDelegateForColumn(column.column);
      if (!delegate) {
        delegate = view->itemDelegate();
      }
      if (delegate) {
        delegate->paint(&painter, option, index);
      }
    };
    for (const HoverPreviewColumn &column : std::as_const(m_columns)) {
      if (column.expanded || column.skipPaint) {
        continue;
      }
      paintColumn(column);
    }
    for (const HoverPreviewColumn &column : std::as_const(m_columns)) {
      if (!column.expanded || column.skipPaint) {
        continue;
      }
      // Paint the expanded cell's own opaque row background before its
      // delegate: on an unselected row the delegate paints text only, so
      // otherwise text and icons from the columns it covers would show through.
      if (rowSelected) {
        painter.fillRect(column.rect, selection);
      } else {
        painter.fillRect(column.rect, surface);
        if (hoverHighlight) {
          painter.fillRect(column.rect, rowHoverColor());
        }
      }
      paintColumn(column);
    }
    painter.restore();
  }

private:
  QPointer<QTableView> m_view;
  int m_row = -1;
  QList<HoverPreviewColumn> m_columns;
};

class RowHoverExpansionFilter final : public QObject {
public:
  explicit RowHoverExpansionFilter(QTableView *view)
      : QObject(view), m_view(view), m_preview(new RowHoverPreview(view)) {
    setObjectName(QStringLiteral("commonUiRowHoverTextExpansion"));
    view->setMouseTracking(true);
    if (QWidget *viewport = view->viewport()) {
      viewport->setMouseTracking(true);
      viewport->installEventFilter(this);
    }
    view->installEventFilter(this);
    for (QScrollBar *bar : {view->verticalScrollBar(), view->horizontalScrollBar()}) {
      if (bar) {
        connect(bar, &QScrollBar::valueChanged, this, [this](int) { hidePreview(); });
      }
    }
    connect(qApp, &QGuiApplication::applicationStateChanged, this,
            [this](Qt::ApplicationState state) {
              if (state != Qt::ApplicationActive) {
                hidePreview();
              }
            });
  }

  bool previewVisible() const { return m_preview && m_preview->isVisible(); }
  int previewRow() const { return m_preview && m_preview->isVisible() ? m_preview->row() : -1; }
  QWidget *previewWidget() const { return m_preview; }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    QTableView *view = m_view;
    if (!view) {
      return false;
    }
    if (watched == view) {
      switch (event->type()) {
      case QEvent::Hide:
      case QEvent::Close:
      case QEvent::Move:
      case QEvent::Wheel:
        hidePreview();
        break;
      default:
        break;
      }
      return false;
    }
    if (watched != view->viewport()) {
      return false;
    }
    switch (event->type()) {
    case QEvent::MouseMove: {
      const QPoint position = static_cast<const QMouseEvent *>(event)->position().toPoint();
      updateForPosition(position);
      break;
    }
    case QEvent::HoverMove: {
      const QPoint position = static_cast<const QHoverEvent *>(event)->position().toPoint();
      updateForPosition(position);
      break;
    }
    case QEvent::Leave:
    case QEvent::HoverLeave:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
    case QEvent::Hide:
    case QEvent::Resize:
      hidePreview();
      break;
    default:
      break;
    }
    return false;
  }

private:
  void updateForPosition(const QPoint &position) {
    QTableView *view = m_view;
    if (!view || !view->model()) {
      hidePreview();
      return;
    }
    const QModelIndex hovered = view->indexAt(position);
    const int row = hovered.isValid() ? hovered.row() : -1;
    if (row < 0) {
      hidePreview();
      return;
    }
    if (row == m_currentRow && m_preview && m_preview->isVisible()) {
      return;
    }
    QList<HoverPreviewColumn> columns;
    QSize previewSize;
    if (!buildLayout(row, &columns, &previewSize)) {
      hidePreview();
      return;
    }
    m_currentRow = row;
    m_preview->setContent(row, columns, previewSize);
    const int top = view->rowViewportPosition(row);
    // A child overlay, not a tooltip window: a top-level window under the
    // pointer makes the viewport emit Leave, which clears the hovered row and
    // hides the preview on its first frame.
    m_preview->move(view->viewport()->mapTo(view, QPoint(0, top)));
    if (!m_preview->isVisible()) {
      m_preview->show();
    }
    m_preview->raise();
  }

  bool buildLayout(int row, QList<HoverPreviewColumn> *columns, QSize *size) const {
    QTableView *view = m_view;
    if (!view || !view->model()) {
      return false;
    }
    const QAbstractItemModel *model = view->model();
    if (row < 0 || row >= model->rowCount()) {
      return false;
    }
    const QHeaderView *header = view->horizontalHeader();
    const int columnCount = model->columnCount();
    bool anyCutOff = false;
    int rightmost = 0;
    for (int visual = 0; visual < header->count(); ++visual) {
      const int column = header->logicalIndex(visual);
      if (column < 0 || column >= columnCount || view->isColumnHidden(column)) {
        continue;
      }
      const QModelIndex index = model->index(row, column);
      if (!index.isValid()) {
        continue;
      }
      const QRect cellRect = view->visualRect(index);
      if (cellRect.isEmpty() || cellRect.right() < 0 || cellRect.left() >= view->viewport()->width()) {
        continue;
      }
      const QString text = index.data(Qt::DisplayRole).toString();
      QFont font = view->font();
      const QVariant fontValue = index.data(Qt::FontRole);
      if (fontValue.canConvert<QFont>()) {
        const QFont itemFont = fontValue.value<QFont>();
        if (!itemFont.family().isEmpty()) {
          font = itemFont;
        }
      }
      Qt::Alignment alignment = Qt::AlignLeft | Qt::AlignVCenter;
      const QVariant alignValue = index.data(Qt::TextAlignmentRole);
      if (alignValue.isValid()) {
        alignment = static_cast<Qt::Alignment>(alignValue.toInt());
      }
      int expandedWidth = cellRect.width();
      if (!text.isEmpty()) {
        const QStyle *style = view->style() ? view->style() : QApplication::style();
        QStyleOptionViewItem option;
        option.initFrom(view);
        option.widget = view;
        option.rect = cellRect;
        option.font = font;
        option.features = QStyleOptionViewItem::HasDisplay;
        option.text = text;
        option.displayAlignment = alignment;
        const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &option, view);
        const int available = textRect.width() >= 0 ? textRect.width() : cellRect.width();
        const int needed = QFontMetrics(font).horizontalAdvance(text);
        if (needed > available) {
          anyCutOff = true;
          const int inset = textHorizontalInset(view, cellRect, text, font, alignment);
          expandedWidth = std::max(expandedWidth, needed + inset + scalePx(4));
        }
      }
      HoverPreviewColumn entry;
      entry.column = column;
      entry.naturalWidth = cellRect.width();
      entry.rect = QRect(cellRect.left(), 0, expandedWidth, view->rowHeight(row));
      entry.expanded = expandedWidth > cellRect.width();
      columns->append(entry);
    }
    // A long cell may cover following cells, but a covered cell must not expand
    // on top of it or paint a tail fragment beyond it.
    int coverRight = std::numeric_limits<int>::min();
    for (HoverPreviewColumn &entry : *columns) {
      if (entry.rect.left() < coverRight) {
        entry.skipPaint = entry.rect.left() + entry.naturalWidth > coverRight;
        entry.expanded = false;
        entry.rect.setWidth(entry.naturalWidth);
        continue;
      }
      if (entry.expanded) {
        coverRight = entry.rect.left() + entry.rect.width();
      }
    }
    for (const HoverPreviewColumn &entry : std::as_const(*columns)) {
      if (!entry.skipPaint) {
        rightmost = std::max(rightmost, entry.rect.left() + entry.rect.width());
      }
    }
    if (!anyCutOff || rightmost <= 0) {
      return false;
    }
    const int height = view->rowHeight(row);
    *size = QSize(std::max(rightmost, view->viewport()->width()), height);
    return true;
  }

  void hidePreview() {
    m_currentRow = -1;
    if (m_preview && m_preview->isVisible()) {
      m_preview->hide();
    }
  }

  QPointer<QTableView> m_view;
  QPointer<RowHoverPreview> m_preview;
  int m_currentRow = -1;
};

RowHoverExpansionFilter *findRowHoverExpansion(const QTableView *view) {
  if (!view) {
    return nullptr;
  }
  return dynamic_cast<RowHoverExpansionFilter *>(view->findChild<QObject *>(
      QStringLiteral("commonUiRowHoverTextExpansion"), Qt::FindDirectChildrenOnly));
}

} // namespace

void enableRowHoverTextExpansion(QTableView *view) {
  if (!view || findRowHoverExpansion(view)) {
    return;
  }
  new RowHoverExpansionFilter(view);
}

void openCellEditorOnClick(QTableWidget *table, const QList<int> &columns) {
  if (!table) {
    return;
  }
  // This helper owns editing: a real cell click is the only trigger. Qt's
  // default triggers (double-click, any key) would otherwise open a second
  // editor behind it and move the text cursor arbitrarily.
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  if (QWidget *viewport = table->viewport()) {
    viewport->setMouseTracking(true);
    auto *filter = findEditableCellCursorFilter(table);
    if (!filter) {
      filter = new EditableCellCursorFilter(table, columns);
      viewport->installEventFilter(filter);
    } else {
      filter->setColumns(columns);
    }
  }
  QObject::connect(table, &QTableWidget::cellClicked, table,
                   [table, columns](int row, int column) {
                     if (!columns.isEmpty() && !columns.contains(column)) {
                       return;
                     }
                     QTableWidgetItem *item = table->item(row, column);
                     if (!item || !item->flags().testFlag(Qt::ItemIsEnabled) ||
                         !item->flags().testFlag(Qt::ItemIsEditable)) {
                       return;
                     }
                     table->editItem(item);
                     // The editor is created by the click's own event loop turn;
                     // open its dropdown once it exists.
                     QTimer::singleShot(0, table, []() {
                       if (auto *combo = qobject_cast<QComboBox *>(QApplication::focusWidget())) {
                         combo->showPopup();
                       }
                     });
                   });
}

TableWidget::TableWidget(QWidget *parent) : QTableWidget(parent) {
  setup();
}

TableWidget::TableWidget(int rows, int columns, QWidget *parent)
    : QTableWidget(rows, columns, parent) {
  setup();
}

void TableWidget::setup() {
  applyTableStyle(this);
  setSelectionBehavior(QAbstractItemView::SelectRows);
  verticalHeader()->setVisible(false);

  auto *header = horizontalHeader();
  header->installEventFilter(this);
  header->setSectionResizeMode(QHeaderView::Interactive);
  header->setSectionsMovable(true);
  header->setSectionsClickable(true);
  header->setStretchLastSection(false);
  header->setMinimumSectionSize(DesignTokens::Table::MinSectionSize);
  enableRowHoverTextExpansion(this);
}

void TableWidget::setResizableColumns(int flexColumn) {
  horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
  setFlexColumn(flexColumn);
}

void TableWidget::enableColumnPersistence(const QString &appName, const QString &tableKey,
                                          int flexColumn) {
  if (m_columnPersistence) {
    delete m_columnPersistence;
  }
  setFlexColumn(flexColumn);
  m_columnPersistence = new ColumnPersistence(this, appName, tableKey, this);
  connect(m_columnPersistence, &ColumnPersistence::columnsChanged, this, [this] {
    // An older saved Qt header state can include its own resize modes.
    setFlexColumn(m_flexColumn);
  });
  m_columnPersistence->restore();
}

void TableWidget::setFlexColumn(int column) {
  auto *header = horizontalHeader();
  if (m_flexColumn != column && m_flexColumn >= 0 && m_flexColumn < header->count() &&
      header->sectionResizeMode(m_flexColumn) == QHeaderView::Stretch) {
    header->setSectionResizeMode(m_flexColumn, QHeaderView::Interactive);
  }
  m_flexColumn = column;
  if (column >= 0 && column < header->count() &&
      header->sectionResizeMode(column) != QHeaderView::Stretch) {
    header->setSectionResizeMode(column, QHeaderView::Stretch);
  }
}

void TableWidget::setHoverRowHighlight(bool enabled) {
  if (m_hoverHighlight == enabled) {
    return;
  }
  m_hoverHighlight = enabled;
  const bool keepTracking =
      enabled || hasEditableCellCursorFilter(this) || findRowHoverExpansion(this) != nullptr;
  setMouseTracking(keepTracking);
  viewport()->setMouseTracking(keepTracking);
  if (enabled) {
    // Cell widgets (a status combo, an action row) sit above the viewport, so
    // the viewport never sees the mouse moving onto them; watch the viewport's
    // children instead and follow their enter/move events.
    viewport()->installEventFilter(this);
    for (QWidget *child : viewport()->findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
      trackCellWidget(child);
    }
  } else {
    for (const QPointer<QWidget> &widget : std::as_const(m_cellWidgets)) {
      if (widget) {
        widget->removeEventFilter(this);
      }
    }
    m_cellWidgets.clear();
    viewport()->removeEventFilter(this);
    setHoveredRow(-1);
  }
  viewport()->update();
}

void TableWidget::enableRowReordering(const QString &mimeType) {
  m_rowReordering = true;
  m_rowMimeType = mimeType;
  setDragEnabled(true);
  setAcceptDrops(true);
  viewport()->setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::InternalMove);
  setDefaultDropAction(Qt::MoveAction);
  setDragDropOverwriteMode(false);
  setDropIndicatorShown(false);
}

void TableWidget::enablePathReorder(const QString &mimeType) {
  m_pathReordering = true;
  m_pathMimeType = mimeType;
  setDragEnabled(true);
  setAcceptDrops(true);
  viewport()->setAcceptDrops(true);
  setDragDropMode(QAbstractItemView::InternalMove);
  setDefaultDropAction(Qt::MoveAction);
  setDragDropOverwriteMode(false);
  setDropIndicatorShown(false);
}

void TableWidget::setRowPathResolver(std::function<QString(int row)> resolver) {
  m_rowPathResolver = std::move(resolver);
}

void TableWidget::setRowTitleResolver(std::function<QString(int row)> resolver) {
  m_rowTitleResolver = std::move(resolver);
}

void TableWidget::setExternalDropAccepting(bool enabled) {
  m_externalDrops = enabled;
  if (enabled) {
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);
  }
}

QString TableWidget::rowPath(int row) const {
  if (m_rowPathResolver) {
    return m_rowPathResolver(row);
  }
  const QTableWidgetItem *cell = item(row, 0);
  return cell ? cell->text() : QString();
}

QString TableWidget::rowTitle(const QString &path) const {
  if (m_rowTitleResolver) {
    for (int row = 0; row < rowCount(); ++row) {
      if (rowPath(row) == path) {
        const QString title = m_rowTitleResolver(row);
        if (!title.isEmpty()) {
          return title;
        }
      }
    }
  }
  return QFileInfo(path).completeBaseName();
}

bool TableWidget::dragHasPaths(const QMimeData *mimeData) const {
  return m_pathReordering && !reorderPathsFrom(mimeData, m_pathMimeType).isEmpty();
}

void TableWidget::setCellCopyShortcutEnabled(bool enabled) {
  if (enabled == (m_copyShortcut != nullptr)) {
    return;
  }
  if (enabled) {
    m_copyShortcut = new QShortcut(QKeySequence::Copy, this);
    m_copyShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(m_copyShortcut, &QShortcut::activated, this, [this]() { copySelectedCells(); });
  } else {
    delete m_copyShortcut;
    m_copyShortcut = nullptr;
  }
}

void TableWidget::setRowDividerAfterRow(int row, const QColor &color) {
  if (row < 0) {
    clearRowDividers();
    return;
  }
  const QColor resolved = color.isValid() ? color : themeColor(ColorRole::ElevatedSurface);
  if (m_rowDividers.value(row) == resolved) {
    return;
  }
  m_rowDividers.insert(row, resolved);
  viewport()->update();
}

void TableWidget::clearRowDividers() {
  if (m_rowDividers.isEmpty()) {
    return;
  }
  m_rowDividers.clear();
  viewport()->update();
}

void TableWidget::paintRowDividers() {
  if (m_rowDividers.isEmpty() || rowCount() == 0) {
    return;
  }
  QPainter painter(viewport());
  for (auto it = m_rowDividers.cbegin(); it != m_rowDividers.cend(); ++it) {
    const int row = it.key();
    if (row < 0 || row >= rowCount()) {
      continue;
    }
    const QRect cell = visualRect(model()->index(row, 0));
    if (!cell.isValid() || cell.bottom() < 0 || cell.top() >= viewport()->height()) {
      continue;
    }
    int y = cell.bottom() + 1;
    if (y >= viewport()->height()) {
      y = cell.bottom();
    }
    const int depth = scalePx(2);
    QColor shade = it.value();
    shade.setAlpha(28);
    QLinearGradient gradient(0, y - depth, 0, y + depth + 1);
    gradient.setColorAt(0.0, QColor(shade.red(), shade.green(), shade.blue(), 0));
    gradient.setColorAt(0.5, shade);
    gradient.setColorAt(1.0, QColor(shade.red(), shade.green(), shade.blue(), 0));
    painter.fillRect(QRect(0, y - depth, viewport()->width(), depth * 2 + 1), gradient);
  }
}

bool TableWidget::copySelectedCells() const {
  QStringList lines;
  const QList<QTableWidgetSelectionRange> ranges = selectedRanges();
  for (const QTableWidgetSelectionRange &range : ranges) {
    for (int row = range.topRow(); row <= range.bottomRow(); ++row) {
      QStringList cells;
      for (int column = range.leftColumn(); column <= range.rightColumn(); ++column) {
        if (const QTableWidgetItem *cell = item(row, column)) {
          cells.append(cell->text());
        }
      }
      lines.append(cells.join(QLatin1Char('\t')));
    }
  }
  if (lines.isEmpty()) {
    if (const QTableWidgetItem *cell = currentItem()) {
      lines.append(cell->text());
    }
  }
  if (lines.isEmpty()) {
    return false;
  }
  return Clipboard::copyText(lines.join(QLatin1Char('\n')));
}

void TableWidget::changeEvent(QEvent *event) {
  // A window losing activation under the cursor reports no leave.
  if (m_hoverHighlight && event->type() == QEvent::ActivationChange && !isActiveWindow()) {
    setHoveredRow(-1);
  }
  QTableWidget::changeEvent(event);
}

void TableWidget::leaveEvent(QEvent *event) {
  if (m_hoverHighlight) {
    // The pointer left the table as a whole, whatever child had it last.
    setHoveredRow(-1);
  }
  QTableWidget::leaveEvent(event);
}

void TableWidget::mouseMoveEvent(QMouseEvent *event) {
  QTableWidget::mouseMoveEvent(event);
  if (m_hoverHighlight) {
    setHoveredRow(indexAt(event->position().toPoint()).row());
  }
}

bool TableWidget::viewportEvent(QEvent *event) {
  if (!m_hoverHighlight) {
    return QTableWidget::viewportEvent(event);
  }
  if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave) {
    setHoveredRow(-1);
  } else if (event->type() == QEvent::Enter || event->type() == QEvent::HoverEnter) {
    // A popup grab ending sends an enter with no position; the pointer is what
    // re-anchors the band after a menu closes without the mouse moving.
    updateHoveredRowAtCursor();
  } else if (event->type() == QEvent::MouseMove || event->type() == QEvent::HoverMove) {
    const QPoint position = event->type() == QEvent::HoverMove
                                ? static_cast<const QHoverEvent *>(event)->position().toPoint()
                                : static_cast<const QMouseEvent *>(event)->position().toPoint();
    setHoveredRow(indexAt(position).row());
  }
  return QTableWidget::viewportEvent(event);
}

bool TableWidget::eventFilter(QObject *watched, QEvent *event) {
  if (!m_hoverHighlight) {
    return QTableWidget::eventFilter(watched, event);
  }
  if (watched == viewport()) {
    // QAbstractItemView parents every cell widget (and an open editor) to the
    // viewport, so track them as they come and go.
    if (event->type() == QEvent::ChildAdded) {
      const auto *childEvent = static_cast<const QChildEvent *>(event);
      if (auto *widget = qobject_cast<QWidget *>(childEvent->child())) {
        trackCellWidget(widget);
      }
    } else if (event->type() == QEvent::ChildRemoved) {
      const auto *childEvent = static_cast<const QChildEvent *>(event);
      if (childEvent->child()->isWidgetType()) {
        // The QWidget part is already gone here, so the tracked QPointer has
        // cleared; drop it without touching the object.
        untrackCellWidget(static_cast<QWidget *>(childEvent->child()));
      }
    }
    return QTableWidget::eventFilter(watched, event);
  }

  auto *widget = qobject_cast<QWidget *>(watched);
  if (!widget || !tracksCellWidget(widget)) {
    return QTableWidget::eventFilter(watched, event);
  }
  // A cell widget hides the viewport from the mouse, so the row highlight has
  // to follow the widget's own enter/move/leave events to stay on the row under
  // the cursor (otherwise it stays behind on the row the viewport last saw).
  if (event->type() == QEvent::Leave || event->type() == QEvent::HoverLeave) {
    setHoveredRow(-1);
  } else if (event->type() == QEvent::Enter || event->type() == QEvent::MouseMove ||
             event->type() == QEvent::HoverMove) {
    QPoint position = widget->rect().center();
    if (event->type() == QEvent::MouseMove) {
      position = static_cast<const QMouseEvent *>(event)->position().toPoint();
    } else if (event->type() == QEvent::HoverMove) {
      position = static_cast<const QHoverEvent *>(event)->position().toPoint();
    }
    setHoveredRow(indexAt(widget->mapTo(viewport(), position)).row());
  }
  return QTableWidget::eventFilter(watched, event);
}

void TableWidget::trackCellWidget(QWidget *widget) {
  if (!widget || widget == viewport() || tracksCellWidget(widget)) {
    return;
  }
  m_cellWidgets.append(widget);
  widget->setMouseTracking(true);
  widget->installEventFilter(this);
}

bool TableWidget::tracksCellWidget(const QWidget *widget) const {
  for (const QPointer<QWidget> &tracked : m_cellWidgets) {
    if (tracked && tracked.data() == widget) {
      return true;
    }
  }
  return false;
}

void TableWidget::untrackCellWidget(QWidget *widget) {
  m_cellWidgets.removeIf([widget](const QPointer<QWidget> &tracked) {
    return tracked.isNull() || tracked.data() == widget;
  });
}

std::optional<QPoint> TableWidget::hoverPointerPosition() const {
  // Offscreen reports a fixed (0, 0) that no pointer event ever delivered here.
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
    return std::nullopt;
  }
  return viewport()->mapFromGlobal(QCursor::pos());
}

void TableWidget::updateHoveredRowAtCursor() {
  if (const std::optional<QPoint> pointer = hoverPointerPosition()) {
    setHoveredRow(indexAt(*pointer).row());
  }
}

int TableWidget::hoverRowToPaint() const {
  // The tracked row is only where the pointer was last reported, so the pointer
  // decides which row it is. -1 (a leave, an inactive window) stays -1 even
  // with the cursor inside.
  if (m_hoveredRow < 0) {
    return -1;
  }
  const std::optional<QPoint> pointer = hoverPointerPosition();
  if (!pointer) {
    return m_hoveredRow;
  }
  if (!viewport()->rect().contains(*pointer)) {
    return -1;
  }
  return indexAt(*pointer).row();
}

void TableWidget::setHoveredRow(int row) {
  if (row == m_hoveredRow) {
    return;
  }
  const int previous = m_hoveredRow;
  m_hoveredRow = row;

  const auto updateRow = [this](int targetRow) {
    if (!model() || targetRow < 0 || targetRow >= model()->rowCount()) {
      return;
    }
    const int top = rowViewportPosition(targetRow);
    viewport()->update(QRect(0, top, viewport()->width(), rowHeight(targetRow)));

    for (int column = 0; column < columnCount(); ++column) {
      if (QWidget *widget = cellWidget(targetRow, column)) {
        widget->update();
      }
    }
  };
  updateRow(previous);
  updateRow(m_hoveredRow);
  if (m_hoveredRow < 0) {
    // Clearing has to leave no trace, even when a cell widget covered the row
    // while the pointer was over it; a full repaint is the cheapest guarantee.
    viewport()->update();
  }
}

void TableWidget::paintEvent(QPaintEvent *event) {
  QTableWidget::paintEvent(event);
  paintRowDividers();
  if (m_showDropPhantom) {
    paintDropPhantom(viewport(), m_dropPhantomRect, m_dropPhantomText);
    return;
  }
  if (m_hoverHighlight) {
    paintRowHoverOverlay(this, hoverRowToPaint());
  }
}


}
