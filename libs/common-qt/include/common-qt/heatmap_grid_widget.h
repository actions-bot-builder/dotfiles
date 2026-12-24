#pragma once

#include <QColor>
#include <QHash>
#include <QList>
#include <QVariant>
#include <QWidget>

#include <functional>

namespace CommonUi {

/// Transposable 2D color-mapped matrix view for ratings, metrics, and activity.
class HeatmapGridWidget : public QWidget {
  Q_OBJECT
public:
  struct Cell {
    int row = 0;
    int col = 0;
    double value = 0.0;
    QString tooltip;
    QVariant userData;
    QString displayText = {};
    QColor textColor = {};
    /// Optional translucent tint painted over the value fill, beneath the
    /// cell text. Useful for preserving value colours while marking status.
    QColor overlayColor = {};
    QColor borderColor = {};
    bool dashedBorder = false;
    bool selectable = true;
    bool activatable = true;
    bool diagonalLine = false;
  };

  explicit HeatmapGridWidget(QWidget *parent = nullptr);

  /// Replaces all data. Cells outside the header dimensions are ignored.
  void setData(const QStringList &rowHeaders, const QStringList &colHeaders,
               const QList<Cell> &cells);
  void setTransposed(bool transposed);
  bool isTransposed() const { return m_transposed; }
  void setMarkedCoordinate(int row, int col);
  void setMarkedColor(const QColor &color);
  void setColorRamp(std::function<QColor(double value)> colorFn);

  QSize sizeHint() const override;
  /// The grid's content size, so a QScrollArea scrolls a show larger than the
  /// viewport instead of painting the outer rows outside its bounds.
  QSize minimumSizeHint() const override;

signals:
  /// Coordinates are always in the original, untransposed data orientation.
  void cellClicked(int row, int col, double value, const QVariant &userData);
  void cellDoubleClicked(int row, int col, double value, const QVariant &userData);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  using Coordinate = quint64;
  static Coordinate coordinateKey(int row, int col);
  QRect cellRect(int row, int col) const;
  bool coordinateAt(const QPoint &position, int *row, int *col) const;
  QColor defaultColor(double value) const;
  void emitCellSignal(const QPoint &position, bool doubleClick);

  QStringList m_rowHeaders;
  QStringList m_colHeaders;
  QHash<Coordinate, Cell> m_cells;
  std::function<QColor(double)> m_colorRamp;
  int m_markedRow = -1;
  int m_markedCol = -1;
  int m_selectedRow = -1;
  int m_selectedCol = -1;
  int m_hoveredRow = -1;
  int m_hoveredCol = -1;
  QColor m_markedColor;
  double m_minValue = 0.0;
  double m_maxValue = 0.0;
  bool m_hasFiniteValues = false;
  bool m_transposed = false;
};

}
