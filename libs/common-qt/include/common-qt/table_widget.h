#pragma once

#include <QColor>
#include <QHash>
#include <QList>
#include <QPointer>
#include <QTableWidget>

#include <functional>
#include <optional>

class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QMimeData;
class QMouseEvent;
class QPaintEvent;
class QShortcut;
class QTableView;

namespace CommonUi {

class ColumnPersistence;

/// Translucent highlight band over the row under the mouse.
void paintRowHoverOverlay(QTableView *view, int row);

/// Enables an immediate, temporary expanded-cell preview while hovering a cell
/// whose text is cut off. Only the single hovered cell expands over its
/// neighbors; hovering any other cell in the row (or leaving the cell) hides
/// the preview immediately so buttons and other columns stay visible and
/// clickable. Called by TableWidget automatically; custom QTableView subclasses
/// can opt in.
void enableRowHoverTextExpansion(QTableView *view);

/// Starts the cell's in-place editor on a single click and, when that editor is
/// a combo box, opens its dropdown too, so a dropdown cell behaves like a menu
/// button. `columns` empty means every editable column. Disables Qt's built-in
/// edit triggers so hovering, double-clicking, or typing cannot open an editor
/// independently of the click handler.
void openCellEditorOnClick(QTableWidget *table, const QList<int> &columns);

/// Reorder drop phantom: tinted row rect with dashed accent border and optional label.
void paintDropPhantom(QWidget *viewport, const QRect &rect, const QString &text);

/// Paths from a path-reorder drag payload (one per line).
QStringList reorderPathsFrom(const QMimeData *mimeData, const QString &mimeType);
QString encodeReorderPaths(const QStringList &paths);

/// Local file paths from a file-manager drag; empty for remote-only drags.
QStringList localFilePathsFromMime(const QMimeData *mimeData);

/// Gap index at `position`: upper half = gap above row, lower half = gap below.
int tableDropGapAt(QTableView *view, const QPoint &position);

QRect tableDropPhantomRect(QTableView *view, int gap);

class TableWidget : public QTableWidget {
  Q_OBJECT

public:
  explicit TableWidget(QWidget *parent = nullptr);
  TableWidget(int rows, int columns, QWidget *parent = nullptr);

  /// Makes columns interactive apart from an optional stretch column. Call after columns exist.
  void setResizableColumns(int flexColumn = -1);

  /// Restores column layout from per-machine store; saves on changes. `tableKey` separates tables.
  void enableColumnPersistence(const QString &appName, const QString &tableKey,
                               int flexColumn = -1);
  bool columnPersistenceEnabled() const { return m_columnPersistence != nullptr; }
  ColumnPersistence *columnPersistence() const { return m_columnPersistence; }

  /// Gives a column Qt's Stretch mode. Pass -1 to return it to Interactive.
  void setFlexColumn(int column);
  int flexColumn() const { return m_flexColumn; }

  /// Translucent band over the row under the mouse. The band is confirmed
  /// against the real pointer, so a popup grab or a rebuilt cell widget cannot
  /// leave it stuck.
  void setHoverRowHighlight(bool enabled);
  bool hoverRowHighlight() const { return m_hoverHighlight; }
  int hoveredRow() const { return m_hoveredRow; }

  /// Enables row drag-reorder; drag carries source row number under `mimeType`.
  /// Emits rowReordered(from, to) with `to` adjusted for removed source row.
  void enableRowReordering(const QString &mimeType);
  bool rowReorderingEnabled() const { return m_rowReordering; }

  /// Path-based reorder: drag carries selected rows' paths (one per line).
  /// Only contiguous selection draggable. Path resolver defaults to column 0 text.
  void enablePathReorder(const QString &mimeType);
  bool pathReorderingEnabled() const { return m_pathReordering; }
  void setRowPathResolver(std::function<QString(int row)> resolver);
  void setRowTitleResolver(std::function<QString(int row)> resolver);

  /// Accepts external file drops; emits filesDropped().
  void setExternalDropAccepting(bool enabled);
  bool externalDropAccepting() const { return m_externalDrops; }

  /// Ctrl+C copies selected cells (tab-separated, one row per line).
  void setCellCopyShortcutEnabled(bool enabled);

  /// Soft inset shade under `row` marking the next section. -1 removes it.
  void setRowDividerAfterRow(int row, const QColor &color = QColor());
  void clearRowDividers();

  bool copySelectedCells() const;

signals:
  void rowReordered(int fromRow, int toRow);

  /// Emitted before reading dragged rows so caller can restore stored order.
  void reorderStarted();
  void reorderDropped(const QStringList &sourcePaths, const QString &destinationPath,
                      bool beforeDestination);
  void filesDropped(const QStringList &filePaths);

protected:
  /// Pointer the hover band follows, in viewport coordinates; nullopt when the
  /// platform has no cursor (offscreen). Tests override it to move the pointer.
  virtual std::optional<QPoint> hoverPointerPosition() const;

  void changeEvent(QEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void leaveEvent(QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  bool viewportEvent(QEvent *event) override;
  void startDrag(Qt::DropActions supportedActions) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dragLeaveEvent(QDragLeaveEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  void setup();
  void trackCellWidget(QWidget *widget);
  bool tracksCellWidget(const QWidget *widget) const;
  void untrackCellWidget(QWidget *widget);
  void setHoveredRow(int row);
  void updateHoveredRowAtCursor();
  int hoverRowToPaint() const;
  int dropGapAt(const QPoint &position) const;
  void updateDropPhantom(const QPoint &position, const QMimeData *mimeData);
  void clearDropPhantom();
  void paintRowDividers();
  QString rowPath(int row) const;
  QString rowTitle(const QString &path) const;
  bool dragHasPaths(const QMimeData *mimeData) const;

  int m_flexColumn = -1;
  bool m_hoverHighlight = false;
  int m_hoveredRow = -1;
  QList<QPointer<QWidget>> m_cellWidgets;
  bool m_rowReordering = false;
  QString m_rowMimeType;
  bool m_pathReordering = false;
  QString m_pathMimeType;
  bool m_externalDrops = false;
  std::function<QString(int row)> m_rowPathResolver;
  std::function<QString(int row)> m_rowTitleResolver;
  bool m_showDropPhantom = false;
  QRect m_dropPhantomRect;
  QString m_dropPhantomText;
  QShortcut *m_copyShortcut = nullptr;
  QHash<int, QColor> m_rowDividers;
  ColumnPersistence *m_columnPersistence = nullptr;
};

}
