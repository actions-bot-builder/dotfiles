#include "common-qt/heatmap_grid_widget.h"

#include "common-qt/color_utils.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QKeyEvent>
#include <QToolTip>


namespace CommonUi {
namespace {
constexpr int kMaxRowHeaderWidth = 112;
constexpr int kRowHeaderHorizontalPadding = 12;
constexpr int kColumnHeaderHeight = 32;
constexpr int kCellWidth = 42;
constexpr int kCellHeight = 28;
constexpr int kCellHorizontalPadding = 3;
constexpr int kCellVerticalPadding = 5;

int computeRowHeaderWidth(const QStringList &visualRows, const QFont &font) {
  if (visualRows.isEmpty()) {
    return 0;
  }
  const QFontMetrics metrics(font);
  int maxWidth = 0;
  for (const QString &label : visualRows) {
    maxWidth = qMax(maxWidth, metrics.horizontalAdvance(label));
  }
  return qMin(kMaxRowHeaderWidth, maxWidth + kRowHeaderHorizontalPadding);
}
}
HeatmapGridWidget::HeatmapGridWidget(QWidget *parent) : QWidget(parent) {
  setMouseTracking(true);
  setAttribute(Qt::WA_Hover, true);
}

void HeatmapGridWidget::setData(const QStringList &rowHeaders, const QStringList &colHeaders,
                                const QList<Cell> &cells) {
  m_rowHeaders = rowHeaders;
  m_colHeaders = colHeaders;
  m_cells.clear();
  m_selectedRow = -1;
  m_selectedCol = -1;
  m_hoveredRow = -1;
  m_hoveredCol = -1;
  m_minValue = std::numeric_limits<double>::infinity();
  m_maxValue = -std::numeric_limits<double>::infinity();
  m_hasFiniteValues = false;
  for (const Cell &cell : cells) {
    if (cell.row < 0 || cell.row >= m_rowHeaders.size() || cell.col < 0 ||
        cell.col >= m_colHeaders.size()) {
      continue;
    }
    m_cells.insert(coordinateKey(cell.row, cell.col), cell);
    if (std::isfinite(cell.value)) {
      m_minValue = qMin(m_minValue, cell.value);
      m_maxValue = qMax(m_maxValue, cell.value);
      m_hasFiniteValues = true;
    }
  }
  updateGeometry();
  update();
}

void HeatmapGridWidget::setTransposed(bool transposed) {
  if (m_transposed == transposed) {
    return;
  }
  m_transposed = transposed;
  updateGeometry();
  update();
}

void HeatmapGridWidget::setMarkedCoordinate(int row, int col) {
  m_markedRow = row;
  m_markedCol = col;
  update();
}

void HeatmapGridWidget::setMarkedColor(const QColor &color) {
  m_markedColor = color;
  update();
}

void HeatmapGridWidget::setColorRamp(std::function<QColor(double)> colorFn) {
  m_colorRamp = std::move(colorFn);
  update();
}

QSize HeatmapGridWidget::sizeHint() const {
  const QStringList &visualRows = m_transposed ? m_colHeaders : m_rowHeaders;
  const QStringList &visualCols = m_transposed ? m_rowHeaders : m_colHeaders;
  const int rowHeaderWidth = computeRowHeaderWidth(visualRows, font());
  return QSize(rowHeaderWidth + visualCols.size() * kCellWidth,
               kColumnHeaderHeight + visualRows.size() * kCellHeight);
}

QSize HeatmapGridWidget::minimumSizeHint() const { return sizeHint(); }

HeatmapGridWidget::Coordinate HeatmapGridWidget::coordinateKey(int row, int col) {
  return (quint64(quint32(row)) << 32) | quint32(col);
}

QRect HeatmapGridWidget::cellRect(int row, int col) const {
  const QStringList &visualRows = m_transposed ? m_colHeaders : m_rowHeaders;
  const int rowHeaderWidth = computeRowHeaderWidth(visualRows, font());
  const int visualRow = m_transposed ? col : row;
  const int visualCol = m_transposed ? row : col;
  return QRect(rowHeaderWidth + visualCol * kCellWidth,
               kColumnHeaderHeight + visualRow * kCellHeight,
               kCellWidth - kCellHorizontalPadding,
               kCellHeight - kCellVerticalPadding);
}

bool HeatmapGridWidget::coordinateAt(const QPoint &position, int *row, int *col) const {
  const QStringList &visualRows = m_transposed ? m_colHeaders : m_rowHeaders;
  const int rowHeaderWidth = computeRowHeaderWidth(visualRows, font());
  if (position.x() < rowHeaderWidth || position.y() < kColumnHeaderHeight) {
    return false;
  }
  const int visualCol = (position.x() - rowHeaderWidth) / kCellWidth;
  const int visualRow = (position.y() - kColumnHeaderHeight) / kCellHeight;
  const int rowCount = visualRows.size();
  const int colCount = m_transposed ? m_rowHeaders.size() : m_colHeaders.size();
  if (visualRow < 0 || visualRow >= rowCount || visualCol < 0 || visualCol >= colCount) {
    return false;
  }
  *row = m_transposed ? visualCol : visualRow;
  *col = m_transposed ? visualRow : visualCol;
  return true;
}

QColor HeatmapGridWidget::defaultColor(double value) const {
  const double amount = m_hasFiniteValues && m_maxValue > m_minValue && std::isfinite(value)
                            ? qBound(0.0, (value - m_minValue) / (m_maxValue - m_minValue), 1.0)
                            : 0.5;
  const QColor from = themeColor(ColorRole::Surface);
  const QColor to = themeColor(ColorRole::Accent);
  const auto channel = [amount](int a, int b) { return qRound(a + (b - a) * amount); };
  return QColor(channel(from.red(), to.red()), channel(from.green(), to.green()),
                channel(from.blue(), to.blue()));
}

void HeatmapGridWidget::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  paintInsetSurface(&painter, QRectF(rect()), themeColor(ColorRole::Surface), scalePx(4));
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setRenderHint(QPainter::TextAntialiasing, true);

  const QStringList &visualRows = m_transposed ? m_colHeaders : m_rowHeaders;
  const QStringList &visualCols = m_transposed ? m_rowHeaders : m_colHeaders;
  const QFontMetrics metrics(font());
  const int rowHeaderWidth = computeRowHeaderWidth(visualRows, font());
  painter.setPen(themeColor(ColorRole::PrimaryText));
  for (int col = 0; col < visualCols.size(); ++col) {
    const QRect header(rowHeaderWidth + col * kCellWidth, 0,
                       kCellWidth - kCellHorizontalPadding,
                       kColumnHeaderHeight);
    const bool marked = m_transposed ? col == m_markedRow : col == m_markedCol;
    painter.setPen(marked && m_markedColor.isValid() ? m_markedColor
                              : themeColor(ColorRole::PrimaryText));
    painter.drawText(header.adjusted(2, 0, -2, 0), Qt::AlignCenter,
                     metrics.elidedText(visualCols.at(col), Qt::ElideRight, header.width() - 4));
  }

  for (int row = 0; row < visualRows.size(); ++row) {
    const QRect header(0, kColumnHeaderHeight + row * kCellHeight, rowHeaderWidth - 4,
                       kCellHeight - kCellVerticalPadding);
    const bool marked = m_transposed ? row == m_markedCol : row == m_markedRow;
    painter.setPen(marked && m_markedColor.isValid() ? m_markedColor
                             : themeColor(ColorRole::PrimaryText));
    painter.drawText(header.adjusted(4, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft,
                     metrics.elidedText(visualRows.at(row), Qt::ElideRight, header.width() - 6));
  }

  for (auto it = m_cells.cbegin(); it != m_cells.cend(); ++it) {
    const Cell &cell = it.value();
    const QRect bounds = cellRect(cell.row, cell.col);
    const QColor fill = m_colorRamp ? m_colorRamp(cell.value) : defaultColor(cell.value);
    paintInsetSurface(&painter, QRectF(bounds), fill, 4);
    if (cell.overlayColor.isValid()) {
      painter.setPen(Qt::NoPen);
      painter.setBrush(cell.overlayColor);
      painter.drawRoundedRect(bounds, 4, 4);
    }
    const bool marked = cell.row == m_markedRow && cell.col == m_markedCol;
    const bool selected = cell.row == m_selectedRow && cell.col == m_selectedCol;
    const bool hovered = cell.row == m_hoveredRow && cell.col == m_hoveredCol;
    if (marked) {
      painter.setPen(QPen(m_markedColor.isValid() ? m_markedColor
                                                  : themeColor(ColorRole::PrimaryText), 2));
    } else if (selected) {
      painter.setPen(QPen(themeColor(ColorRole::Accent), 2));
    } else if (hovered) {
      painter.setPen(QPen(themeColor(ColorRole::PrimaryText), 2));
    } else if (cell.borderColor.isValid()) {
      const QColor border = cell.borderColor;
      painter.setPen(QPen(border, 1, cell.dashedBorder ? Qt::DashLine : Qt::SolidLine));
    } else {
      painter.setPen(Qt::NoPen);
    }
    if (marked || selected || hovered || cell.borderColor.isValid()) {
      painter.setBrush(Qt::NoBrush);
      painter.drawRoundedRect(bounds, 4, 4);
    }
    const QColor textColor =
        cell.textColor.isValid() ? cell.textColor : ColorUtils::accessibleTextColor(fill);
    if (cell.diagonalLine) {
      const QRectF lineRect = QRectF(bounds).adjusted(3.5, 3.5, -3.5, -3.5);
      if (lineRect.width() > 0.0 && lineRect.height() > 0.0) {
        painter.setPen(QPen(textColor, 1.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(lineRect.bottomLeft(), lineRect.topRight());
      }
    }
    painter.setPen(textColor);
    const QString text = cell.displayText.isNull()
                             ? QString::number(cell.value, 'g', 3)
                             : cell.displayText;
    painter.drawText(bounds, Qt::AlignCenter, text);
  }
}

void HeatmapGridWidget::mouseMoveEvent(QMouseEvent *event) {
  int row = -1;
  int col = -1;
  if (coordinateAt(event->position().toPoint(), &row, &col)) {
    const auto it = m_cells.constFind(coordinateKey(row, col));
    if (it != m_cells.cend()) {
      if (row != m_hoveredRow || col != m_hoveredCol) {
        m_hoveredRow = row;
        m_hoveredCol = col;
        update();
      }
      const Cell &cell = it.value();
      QString tooltip = cell.tooltip;
      if (tooltip.isEmpty()) {
        tooltip = QStringLiteral("%1 / %2: %3")
                      .arg(m_rowHeaders.value(row), m_colHeaders.value(col),
                           QString::number(cell.value, 'g', 6));
      }
      QToolTip::showText(event->globalPosition().toPoint(), tooltip, this, cellRect(row, col));
      return;
    }
  }
  if (m_hoveredRow != -1 || m_hoveredCol != -1) {
    m_hoveredRow = -1;
    m_hoveredCol = -1;
    update();
  }
  QToolTip::hideText();
  QWidget::mouseMoveEvent(event);
}

void HeatmapGridWidget::leaveEvent(QEvent *event) {
  m_hoveredRow = -1;
  m_hoveredCol = -1;
  QToolTip::hideText();
  update();
  QWidget::leaveEvent(event);
}

void HeatmapGridWidget::emitCellSignal(const QPoint &position, bool doubleClick) {
  int row = -1;
  int col = -1;
  if (!coordinateAt(position, &row, &col)) {
    return;
  }
  const auto it = m_cells.constFind(coordinateKey(row, col));
  if (it == m_cells.cend()) {
    return;
  }
  const Cell &cell = it.value();
  if (cell.selectable) {
    m_selectedRow = row;
    m_selectedCol = col;
    update();
  }
  if (doubleClick) {
    if (cell.activatable) {
      emit cellDoubleClicked(row, col, cell.value, cell.userData);
    }
  } else if (cell.selectable) {
    emit cellClicked(row, col, cell.value, cell.userData);
  }
}

void HeatmapGridWidget::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    if (m_selectedRow < 0 || m_selectedCol < 0) {
      for (int col = 0; col < m_colHeaders.size(); ++col) {
        for (int row = 0; row < m_rowHeaders.size(); ++row) {
          const auto it = m_cells.constFind(coordinateKey(row, col));
          if (it != m_cells.cend() && it->selectable) {
            m_selectedRow = row;
            m_selectedCol = col;
            update();
            emit cellClicked(row, col, it->value, it->userData);
            event->accept();
            return;
          }
        }
      }
    } else {
      const auto it = m_cells.constFind(coordinateKey(m_selectedRow, m_selectedCol));
      if (it != m_cells.cend() && it->activatable) {
        emit cellDoubleClicked(m_selectedRow, m_selectedCol, it->value, it->userData);
        event->accept();
        return;
      }
    }
  }
  QWidget::keyPressEvent(event);
}

void HeatmapGridWidget::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    emitCellSignal(event->position().toPoint(), false);
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

void HeatmapGridWidget::mouseDoubleClickEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    emitCellSignal(event->position().toPoint(), true);
    event->accept();
    return;
  }
  QWidget::mouseDoubleClickEvent(event);
}

}
