#include <common-qt/column_persistence.h>
#include <common-qt/context_menu.h>
#include <common-qt/file_mtime_guard.h>
#include <common-qt/json_store.h>
#include <common-qt/proxy_style.h>
#include <common-qt/table_action_column.h>
#include <common-qt/table_widget.h>
#include <common-qt/splitter.h>
#include <common-qt/theme.h>

#include "test_environment.h"

#include <common-qt/widgets.h>
#include <QComboBox>
#include <QCommonStyle>
#include <QContextMenuEvent>
#include <QFont>
#include <QItemSelectionModel>
#include <QMenu>
#include <QPainter>
#include <QProxyStyle>
#include <QScrollBar>
#include <QStyle>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTimer>
#include <QWindow>
#include <QtTest>

namespace {

const QString kMimeType = QStringLiteral("application/x-common-qt-test-row");

class CapturingItemTextStyle final : public QProxyStyle {
public:
  CapturingItemTextStyle() : QProxyStyle(new QCommonStyle) {}

  mutable QString capturedText;
  mutable Qt::TextElideMode capturedElideMode = Qt::ElideRight;

  void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                   const QWidget *widget = nullptr) const override {
    if (element == CE_ItemViewItem) {
      const auto *itemOption = qstyleoption_cast<const QStyleOptionViewItem *>(option);
      if (itemOption && (itemOption->text.startsWith(QStringLiteral("string")) ||
                         itemOption->text.startsWith(QStringLiteral("Clovis")))) {
        capturedText = itemOption->text;
        capturedElideMode = itemOption->textElideMode;
      }
    }
    QProxyStyle::drawControl(element, option, painter, widget);
  }
};

struct TableFixture {
  CommonUi::TableWidget table{4, 2};

  TableFixture() {
    for (int row = 0; row < table.rowCount(); ++row) {
      for (int column = 0; column < table.columnCount(); ++column) {
        table.setItem(row, column,
                      new QTableWidgetItem(QStringLiteral("r%1c%2").arg(row).arg(column)));
      }
      table.setRowHeight(row, 24);
    }
    table.resize(300, 200);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
  }

  QPoint rowCenter(int row) const {
    return table.visualRect(table.model()->index(row, 0)).center();
  }

  void drop(int sourceRow, const QPoint &position, int expectedFrom, int expectedTo) {
    QMimeData mime;
    mime.setData(kMimeType, QByteArray::number(sourceRow));
    QSignalSpy spy(&table, &CommonUi::TableWidget::rowReordered);
    QDragEnterEvent enter(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(table.viewport(), &enter);
    QDragMoveEvent move(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(table.viewport(), &move);
    QDropEvent event(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(table.viewport(), &event);
    if (expectedFrom < 0) {
      QCOMPARE(spy.count(), 0);
    } else {
      QCOMPARE(spy.count(), 1);
      QCOMPARE(spy.first().at(0).toInt(), expectedFrom);
      QCOMPARE(spy.first().at(1).toInt(), expectedTo);
    }
  }
};

/// The band follows a real pointer, which the offscreen platform cannot report;
/// this table delivers the position the paint code should see.
class PointerTable : public CommonUi::TableWidget {
public:
  using CommonUi::TableWidget::TableWidget;
  std::optional<QPoint> pointer;

protected:
  std::optional<QPoint> hoverPointerPosition() const override { return pointer; }
};

/// startDrag is protected; the path-reorder test calls it directly because the
/// bug is in the row reading, not in the drag manager.
class PathReorderTable : public CommonUi::TableWidget {
public:
  using CommonUi::TableWidget::TableWidget;
  using CommonUi::TableWidget::startDrag;
};

class RecordingItemDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  mutable QRect recordedRect;
  mutable QRect recordedRow1Rect;
  mutable QList<int> paintedColumns;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    if (index.row() == 0) {
      paintedColumns.append(index.column());
    }
    if (index.row() == 0 && index.column() == 1) {
      recordedRect = option.rect;
    }
    if (index.row() == 1 && index.column() == 1) {
      recordedRow1Rect = option.rect;
    }
    QStyledItemDelegate::paint(painter, option, index);
  }
};

} // namespace

class TableWidgetTest : public QObject {
  Q_OBJECT

private slots:
  void hoverTracksTheMouseAndClearsOnLeave();
  void hoverShowsExpandedRowPreviewForCutOffTextAndHidesInstantly();
  void cellWidgetHoverTracksItsRow();
  void realMouseMoveOntoCellWidgetTracksItsRow();
  void realMouseLeaveFromCellWidgetClearsHover();
  void recreatingTheCellWidgetUnderTheMouseDoesNotStick();
  void cellWidgetHoverOverlayIsRepaintedAway();
  void staleHoverRowIsNotPaintedWhenThePointerIsElsewhere();
  void deactivationClearsTheHoverRow();
  void destroyingTheTableWithCellWidgetsDoesNotCrash();
  void copyShortcutCopiesSelectedCells();
  void copyFallsBackToCurrentCell();
  void openCellEditorOnClickUsesPointingHandCursor();
  void openCellEditorOnClickDisablesQtEditTriggers();
  void cellTextElidesAtTheLastFittingCharacter();
  void contentSizedColumnPaintsItsFullText();
  void contentSizedHeaderPaintsItsFullLabel_data();
  void contentSizedHeaderPaintsItsFullLabel();
  void contentSizedActionsFitWhenTheSplitterMoves_data();
  void contentSizedActionsFitWhenTheSplitterMoves();
  void reorderDropAdjustsForRemovedRow();
  void reorderOntoItselfDoesNothing();
  void pathReorderReadsRowsAfterSortReset();
  void foreignDropIsIgnored();
  void rowDividerUsesAnInsetShadeUnderTheSectionRow();
  void headerColumnMenuUsesCompactContextMenuTypography();
  void columnPersistenceRoundTrips();
  void columnPersistenceReconcilesAColumnCountChange();
  void columnPersistenceFollowsTheLastVisibleColumn();
  void columnPersistencePreservesHiddenWidthAndSkipsNoOpSaves();
  void columnPersistenceKeepsLegacyHeaderUntouchedUntilChanged();
  void tableHeaderRemainsSquareNearSplitter();

private:
  TestEnvironment m_environment;
};

void TableWidgetTest::hoverTracksTheMouseAndClearsOnLeave() {
  TableFixture fx;
  fx.table.setHoverRowHighlight(true);
  QCOMPARE(fx.table.hoveredRow(), -1);

  // The widget overload of QTest::mouseMove delivers nothing the view can read
  // a position from; move the cursor over the window like a user would.
  QWindow *window = fx.table.window()->windowHandle();
  QVERIFY(window);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(1)));
  QCOMPARE(fx.table.hoveredRow(), 1);

  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(fx.table.viewport(), &leave);
  QCOMPARE(fx.table.hoveredRow(), -1);

  fx.table.setHoverRowHighlight(false);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(2)));
  QCOMPARE(fx.table.hoveredRow(), -1);
}

void TableWidgetTest::hoverShowsExpandedRowPreviewForCutOffTextAndHidesInstantly() {
  TableFixture fx;
  fx.table.setHoverRowHighlight(false);
  fx.table.horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  fx.table.setColumnWidth(0, 60);
  fx.table.setColumnWidth(1, 80);
  fx.table.resize(420, 200);
  auto *delegate = new RecordingItemDelegate(&fx.table);
  fx.table.setItemDelegate(delegate);
  const QString longText = QStringLiteral("a very long track title that cannot possibly fit");
  const QString secondLongText = QStringLiteral("second long cell value that is cut");
  fx.table.item(0, 0)->setText(longText);
  fx.table.item(0, 1)->setText(QStringLiteral("ok"));
  fx.table.item(1, 0)->setText(longText);
  fx.table.item(1, 1)->setText(secondLongText);
  fx.table.item(3, 0)->setText(QStringLiteral("a"));
  fx.table.item(3, 1)->setText(QStringLiteral("b"));
  QApplication::processEvents();

  auto *preview = fx.table.findChild<QWidget *>(QStringLiteral("commonUiRowHoverPreview"));
  QVERIFY(preview);
  QVERIFY(!preview->isVisible());

  const auto moveAtCell = [&fx](int row, int column) {
    const QPoint pos = fx.table.visualRect(fx.table.model()->index(row, column)).center();
    QMouseEvent move(QEvent::MouseMove, pos, fx.table.viewport()->mapToGlobal(pos),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(fx.table.viewport(), &move);
    QApplication::processEvents();
  };

  const auto previewLeftInViewport = [&fx, preview] {
    return fx.table.viewport()->mapFromParent(preview->pos()).x();
  };

  moveAtCell(0, 0);
  QVERIFY(preview->isVisible());
  QCOMPARE(preview->height(), fx.table.rowHeight(0));
  QVERIFY(preview->width() > QFontMetrics(fx.table.font()).horizontalAdvance(longText));
  QCOMPARE(previewLeftInViewport(),
           fx.table.visualRect(fx.table.model()->index(0, 0)).left());
  delegate->recordedRect = {};
  delegate->paintedColumns.clear();
  preview->grab();
  // Only the single hovered cell is painted inside the preview; neighboring
  // columns are never drawn or covered when they are not hovered.
  QCOMPARE(delegate->paintedColumns, (QList<int>{0}));
  QVERIFY(delegate->recordedRect.isNull());
  const int firstRowY = preview->mapToGlobal(QPoint(0, 0)).y();

  // Hovering a fitting cell in the same row hides the preview immediately so
  // other columns and buttons stay visible and clickable.
  moveAtCell(0, 1);
  QVERIFY(!preview->isVisible());

  // On row 1 both cells are cut off: hovering column 0 expands only column 0.
  moveAtCell(1, 0);
  QVERIFY(preview->isVisible());
  QVERIFY(preview->mapToGlobal(QPoint(0, 0)).y() > firstRowY);
  delegate->recordedRow1Rect = {};
  preview->grab();
  QVERIFY(delegate->recordedRow1Rect.isNull());

  // Switching to column 1 on the same row moves the preview to column 1 alone.
  moveAtCell(1, 1);
  QVERIFY(preview->isVisible());
  const QRect row1Col1 = fx.table.visualRect(fx.table.model()->index(1, 1));
  QCOMPARE(previewLeftInViewport(), row1Col1.left());
  QVERIFY(preview->width() > QFontMetrics(fx.table.font()).horizontalAdvance(secondLongText));
  delegate->recordedRow1Rect = {};
  preview->grab();
  QCOMPARE(delegate->recordedRow1Rect.left(), 0);
  QCOMPARE(delegate->recordedRow1Rect.width(), preview->width());

  // Moving onto a cell widget hides the preview even without a viewport Leave.
  auto *button = new QWidget;
  fx.table.setCellWidget(1, 0, button);
  QEvent widgetEnter(QEvent::Enter);
  QCoreApplication::sendEvent(button, &widgetEnter);
  QVERIFY(!preview->isVisible());

  // A cut-off cell near the right edge stays inside the viewport width.
  fx.table.setColumnWidth(0, fx.table.viewport()->width() - 80);
  QApplication::processEvents();
  moveAtCell(1, 1);
  QVERIFY(preview->isVisible());
  QVERIFY(previewLeftInViewport() + preview->width() <=
          fx.table.viewport()->width());
  QVERIFY(preview->width() > QFontMetrics(fx.table.font()).horizontalAdvance(secondLongText));
  fx.table.setColumnWidth(0, 60);
  fx.table.setColumnWidth(1, 80);
  QApplication::processEvents();

  // A row whose text fits shows no preview and hides the previous one.
  moveAtCell(3, 0);
  QVERIFY(!preview->isVisible());

  moveAtCell(0, 0);
  QVERIFY(preview->isVisible());
  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(fx.table.viewport(), &leave);
  QVERIFY(!preview->isVisible());

  // Turning off the hover band must not turn off text expansion.
  fx.table.setHoverRowHighlight(false);
  moveAtCell(0, 0);
  QVERIFY(preview->isVisible());

  // The preview must be an internal overlay rather than a tooltip window:
  // showing a top-level window under the pointer makes the viewport emit
  // Leave, which hides the preview after a single frame and clears the hover
  // highlight.
  QVERIFY(!preview->isWindow());
  QCOMPARE(preview->parentWidget(), &fx.table);

  // With hover highlighting enabled the overlay keeps the row's hover band,
  // instead of covering it with the plain surface colour.
  fx.table.setHoverRowHighlight(true);
  moveAtCell(0, 0);
  QVERIFY(preview->isVisible());
  QImage expected(1, 1, QImage::Format_ARGB32_Premultiplied);
  expected.fill(Qt::transparent);
  {
    QPainter painter(&expected);
    painter.fillRect(expected.rect(), CommonUi::themeColor(CommonUi::ColorRole::Surface));
    painter.fillRect(expected.rect(), CommonUi::rowHoverColor());
  }
  const QColor hoveredBackground = expected.pixelColor(0, 0);
  const QImage previewImage = preview->grab().toImage();
  int hoveredPixels = 0;
  for (int y = 0; y < previewImage.height(); ++y) {
    for (int x = 0; x < previewImage.width(); ++x) {
      if (previewImage.pixelColor(x, y) == hoveredBackground) {
        ++hoveredPixels;
      }
    }
  }
  QVERIFY2(hoveredPixels > previewImage.width() * 4,
           "the expanded row preview lost the hovered row background");
}

void TableWidgetTest::cellWidgetHoverTracksItsRow() {
  TableFixture fx;
  // Existing child widgets are picked up when hover tracking starts, and ones
  // added later through the viewport are picked up as they are inserted.
  auto *existing = new QWidget;
  fx.table.setCellWidget(2, 1, existing);
  fx.table.setHoverRowHighlight(true);
  QCOMPARE(fx.table.hoveredRow(), -1);

  QEvent existingEnter(QEvent::Enter);
  QCoreApplication::sendEvent(existing, &existingEnter);
  QCOMPARE(fx.table.hoveredRow(), 2);

  auto *late = new QWidget;
  fx.table.setCellWidget(3, 0, late);
  QEvent lateEnter(QEvent::Enter);
  QCoreApplication::sendEvent(late, &lateEnter);
  QCOMPARE(fx.table.hoveredRow(), 3);

  QEvent lateLeave(QEvent::Leave);
  QCoreApplication::sendEvent(late, &lateLeave);
  QCOMPARE(fx.table.hoveredRow(), -1);
}

void TableWidgetTest::realMouseMoveOntoCellWidgetTracksItsRow() {
  TableFixture fx;
  auto *combo = new QComboBox;
  fx.table.setCellWidget(2, 1, combo);
  fx.table.setHoverRowHighlight(true);

  QWindow *window = fx.table.window()->windowHandle();
  QVERIFY(window);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(0)));
  QCOMPARE(fx.table.hoveredRow(), 0);

  QTest::mouseMove(window, combo->mapTo(fx.table.window(), combo->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), 2);
}

void TableWidgetTest::realMouseLeaveFromCellWidgetClearsHover() {
  TableFixture fx;
  auto *combo = new QComboBox;
  fx.table.setCellWidget(2, 1, combo);
  fx.table.setHoverRowHighlight(true);

  QWindow *window = fx.table.window()->windowHandle();
  QVERIFY(window);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(0)));
  QCOMPARE(fx.table.hoveredRow(), 0);
  QTest::mouseMove(window, combo->mapTo(fx.table.window(), combo->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), 2);

  // Moving off the cell widget onto the header must clear the highlight even
  // though the viewport never sees a move: leaving the widget is the only cue.
  QTest::mouseMove(window, fx.table.horizontalHeader()->mapTo(
                              fx.table.window(), fx.table.horizontalHeader()->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), -1);
}

void TableWidgetTest::recreatingTheCellWidgetUnderTheMouseDoesNotStick() {
  TableFixture fx;
  auto *combo = new QComboBox;
  fx.table.setCellWidget(2, 1, combo);
  fx.table.setHoverRowHighlight(true);

  QWindow *window = fx.table.window()->windowHandle();
  QVERIFY(window);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(0)));
  QTest::mouseMove(window, combo->mapTo(fx.table.window(), combo->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), 2);

  // A row refresh removes and recreates the status combo while the pointer is
  // over it; the deleted widget cannot deliver its own Leave.
  fx.table.removeCellWidget(2, 1);
  delete combo;
  auto *replacement = new QComboBox;
  fx.table.setCellWidget(2, 1, replacement);
  QTest::mouseMove(window, fx.table.horizontalHeader()->mapTo(
                              fx.table.window(), fx.table.horizontalHeader()->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), -1);
}

void TableWidgetTest::cellWidgetHoverOverlayIsRepaintedAway() {
  TableFixture fx;
  auto *combo = new QComboBox;
  fx.table.setCellWidget(2, 1, combo);
  fx.table.setHoverRowHighlight(true);

  QWindow *window = fx.table.window()->windowHandle();
  QVERIFY(window);
  QTest::mouseMove(window, fx.table.viewport()->mapTo(fx.table.window(), fx.rowCenter(0)));
  QTest::mouseMove(window, combo->mapTo(fx.table.window(), combo->rect().center()));
  QCOMPARE(fx.table.hoveredRow(), 2);

  // The combo paints over the band, so sample the same row next to it. grab()
  // returns table coordinates, hence the mapping out of the viewport.
  const QPoint pixel = fx.table.viewport()->mapTo(
      &fx.table, fx.table.visualRect(fx.table.model()->index(2, 0)).center());
  const QColor hovered = fx.table.grab().toImage().pixelColor(pixel);

  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(combo, &leave);
  QCOMPARE(fx.table.hoveredRow(), -1);

  const QColor cleared = fx.table.grab().toImage().pixelColor(pixel);
  QVERIFY2(cleared != hovered,
           qPrintable(QStringLiteral("the overlay under the cell widget was not repainted: %1")
                          .arg(cleared.name())));
}

void TableWidgetTest::staleHoverRowIsNotPaintedWhenThePointerIsElsewhere() {
  PointerTable table(3, 2);
  for (int row = 0; row < table.rowCount(); ++row) {
    for (int column = 0; column < table.columnCount(); ++column) {
      table.setItem(row, column,
                    new QTableWidgetItem(QStringLiteral("r%1c%2").arg(row).arg(column)));
    }
    table.setRowHeight(row, 24);
  }
  auto *widget = new QWidget;
  table.setCellWidget(2, 1, widget);

  const auto probe = [&table](int row) {
    return table.visualRect(table.model()->index(row, 0)).center();
  };
  const auto pixel = [&table](const QPoint &point) {
    return table.viewport()->grab().toImage().pixelColor(point);
  };
  const QColor plainRow0 = pixel(probe(0));
  const QColor plainRow2 = pixel(probe(2));

  // The pointer was last reported over row 2, on a cell widget that then
  // rebuilt itself; the row the events left behind is row 2.
  table.setHoverRowHighlight(true);
  QEvent enter(QEvent::Enter);
  QCoreApplication::sendEvent(widget, &enter);
  QCOMPARE(table.hoveredRow(), 2);
  QVERIFY2(pixel(probe(2)) != plainRow2, "the hover band was never painted");

  // The pointer is really over row 0 now, but nothing reported the leave from
  // the rebuilt widget. What is painted must follow the pointer, not the track.
  table.pointer = probe(0);
  QVERIFY2(pixel(probe(2)) == plainRow2, "the stale row kept its hover band");
  QVERIFY2(pixel(probe(0)) != plainRow0, "the row under the pointer lost the hover band");

  // Off the table entirely: no row may stay banded.
  table.pointer = QPoint(-5, 5);
  QVERIFY2(pixel(probe(0)) == plainRow0, "the hover band outlived the pointer leaving");
  QVERIFY2(pixel(probe(2)) == plainRow2, "the hover band outlived the pointer leaving");

  // A popup grab ending delivers an enter without a position; the band has to
  // re-anchor on the row under the pointer again.
  table.pointer = probe(1);
  QEvent reenter(QEvent::Enter);
  QCoreApplication::sendEvent(table.viewport(), &reenter);
  QCOMPARE(table.hoveredRow(), 1);
}

void TableWidgetTest::deactivationClearsTheHoverRow() {
  PointerTable table(2, 1);
  for (int row = 0; row < table.rowCount(); ++row) {
    table.setItem(row, 0, new QTableWidgetItem(QStringLiteral("r%1").arg(row)));
    table.setRowHeight(row, 24);
  }
  const QPoint probe = table.visualRect(table.model()->index(1, 0)).center();
  const auto pixel = [&table, &probe] {
    return table.viewport()->grab().toImage().pixelColor(probe);
  };
  const QColor plain = pixel();

  table.pointer = probe;
  table.setHoverRowHighlight(true);
  QEvent enter(QEvent::Enter);
  QCoreApplication::sendEvent(table.viewport(), &enter);
  QCOMPARE(table.hoveredRow(), 1);
  QVERIFY2(pixel() != plain, "the hover band was never painted");

  // The pointer never left, so no Leave arrives: the window losing activation is
  // the only thing that can clear the row.
  QEvent deactivate(QEvent::ActivationChange);
  QCoreApplication::sendEvent(&table, &deactivate);
  QCOMPARE(table.hoveredRow(), -1);
  QVERIFY(table.pointer && table.viewport()->rect().contains(*table.pointer));
  QVERIFY2(pixel() == plain, "a cleared hover row was painted back from the pointer");
}

void TableWidgetTest::destroyingTheTableWithCellWidgetsDoesNotCrash() {
  auto *table = new CommonUi::TableWidget(1, 1);
  table->setCellWidget(0, 0, new QComboBox);
  table->setHoverRowHighlight(true);
  // The viewport deletes its cell widgets while the table is going away; a
  // tracked raw pointer would be touched after the widget was destroyed.
  delete table;

  QMouseEvent move(QEvent::MouseMove, QPointF(10, 10), QPointF(10, 10), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(qApp, &move);
}

void TableWidgetTest::copyShortcutCopiesSelectedCells() {
  TableFixture fx;
  fx.table.setCellCopyShortcutEnabled(true);
  QCOMPARE(fx.table.findChildren<QShortcut *>().size(), 1);

  QApplication::clipboard()->clear();
  fx.table.setRangeSelected(QTableWidgetSelectionRange(0, 0, 1, 1), true);
  QVERIFY(fx.table.copySelectedCells());
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("r0c0\tr0c1\nr1c0\tr1c1"));

  fx.table.setCellCopyShortcutEnabled(false);
  QCOMPARE(fx.table.findChildren<QShortcut *>().size(), 0);
}

void TableWidgetTest::copyFallsBackToCurrentCell() {
  TableFixture fx;
  QApplication::clipboard()->clear();
  // NoUpdate sets the current cell without selecting its row.
  fx.table.selectionModel()->setCurrentIndex(fx.table.model()->index(2, 1),
                                             QItemSelectionModel::NoUpdate);
  QVERIFY(fx.table.copySelectedCells());
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("r2c1"));
}

void TableWidgetTest::openCellEditorOnClickUsesPointingHandCursor() {
  CommonUi::TableWidget table(2, 3);
  table.setEditTriggers(QAbstractItemView::NoEditTriggers);
  // Default QTableWidgetItem flags include ItemIsEditable; columns outside the
  // click-edit list must still keep the normal cursor.
  table.setItem(0, 0, new QTableWidgetItem(QStringLiteral("Title")));

  auto *editable = new QTableWidgetItem(QStringLiteral("TV"));
  editable->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
  table.setItem(0, 1, editable);

  auto *disabled = new QTableWidgetItem(QStringLiteral("Disabled"));
  disabled->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEditable);
  table.setItem(0, 2, disabled);

  auto *readOnly = new QTableWidgetItem(QStringLiteral("NEW"));
  readOnly->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
  table.setItem(1, 1, readOnly);

  for (int row = 0; row < table.rowCount(); ++row) {
    table.setRowHeight(row, 24);
  }
  CommonUi::openCellEditorOnClick(&table, {1, 2});
  table.setHoverRowHighlight(true);
  table.setHoverRowHighlight(false);
  table.resize(360, 160);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));

  QWindow *window = table.window()->windowHandle();
  QVERIFY(window);
  const auto cellCenter = [&table](int row, int column) {
    return table.viewport()->mapTo(table.window(),
                                   table.visualRect(table.model()->index(row, column)).center());
  };

  QTest::mouseMove(window, cellCenter(0, 1));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::PointingHandCursor);

  QTest::mouseMove(window, cellCenter(1, 1));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::ArrowCursor);

  QTest::mouseMove(window, cellCenter(0, 0));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::ArrowCursor);

  QTest::mouseMove(window, cellCenter(0, 1));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::PointingHandCursor);

  QTest::mouseMove(window, cellCenter(0, 2));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::ArrowCursor);

  QTest::mouseMove(window, cellCenter(0, 1));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::PointingHandCursor);

  // Row 1, column 2 has no item.
  QTest::mouseMove(window, cellCenter(1, 2));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::ArrowCursor);

  QTest::mouseMove(window, cellCenter(0, 1));
  QCOMPARE(table.viewport()->cursor().shape(), Qt::PointingHandCursor);

  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(table.viewport(), &leave);
  QCOMPARE(table.viewport()->cursor().shape(), Qt::ArrowCursor);
}

void TableWidgetTest::openCellEditorOnClickDisablesQtEditTriggers() {
  CommonUi::TableWidget table(1, 2);
  auto *editable = new QTableWidgetItem(QStringLiteral("USB"));
  editable->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
  table.setItem(0, 1, editable);
  table.setRowHeight(0, 24);

  // Leave the table with QTableWidget's default edit triggers on; the helper
  // must own editing so nothing opens behind its click handler.
  QVERIFY(table.editTriggers() != QAbstractItemView::NoEditTriggers);
  CommonUi::openCellEditorOnClick(&table, {1});
  QVERIFY(table.editTriggers() == QAbstractItemView::NoEditTriggers);

  table.resize(360, 160);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));
  const QPoint cellCenter = table.visualRect(table.model()->index(0, 1)).center();

  // Hover only changes the cursor; it never opens an editor.
  QMouseEvent hover(QEvent::MouseMove, QPointF(cellCenter),
                    QPointF(table.viewport()->mapToGlobal(cellCenter)),
                    Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QCoreApplication::sendEvent(table.viewport(), &hover);
  QCOMPARE(table.viewport()->cursor().shape(), Qt::PointingHandCursor);
  QVERIFY(table.viewport()->findChildren<QLineEdit *>().isEmpty());

  // Selecting the editable cell and typing must not open Qt's editor either.
  table.setCurrentCell(0, 1);
  QTest::keyClick(&table, Qt::Key_A);
  QApplication::processEvents();
  QVERIFY(table.viewport()->findChildren<QLineEdit *>().isEmpty());

  // A real click still starts the editor as documented.
  QTest::mouseClick(table.viewport(), Qt::LeftButton, Qt::NoModifier, cellCenter);
  QTRY_VERIFY(table.viewport()->findChild<QLineEdit *>() != nullptr);
}

void TableWidgetTest::cellTextElidesAtTheLastFittingCharacter() {
  CapturingItemTextStyle captureStyle;
  TableFixture fx;
  fx.table.setStyle(&captureStyle);
  fx.table.resize(500, 200);
  fx.table.horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  const QString source = QStringLiteral("string loooongstring");
  fx.table.item(0, 0)->setText(source);

  const QString expected = QStringLiteral("string lo…");
  int widthForExpected = -1;
  for (int width = 40; width <= 280; ++width) {
    fx.table.setColumnWidth(0, width);
    captureStyle.capturedText.clear();
    fx.table.viewport()->grab();
    if (captureStyle.capturedText == expected) {
      widthForExpected = width;
      break;
    }
  }
  QVERIFY2(widthForExpected >= 0, "the table never displayed the last fitting prefix");
  QCOMPARE(captureStyle.capturedElideMode, Qt::ElideNone);

  fx.table.setColumnWidth(0, widthForExpected - 1);
  captureStyle.capturedText.clear();
  fx.table.viewport()->grab();
  QCOMPARE(captureStyle.capturedText, QStringLiteral("string l…"));
  QCOMPARE(captureStyle.capturedElideMode, Qt::ElideNone);
}

void TableWidgetTest::contentSizedColumnPaintsItsFullText() {
  CapturingItemTextStyle style;
  CommonUi::TableWidget table(1, 1);
  table.setStyle(&style);
  table.setWordWrap(false);
  table.setHorizontalHeaderLabels({QStringLiteral("Name")});
  const QString name = QStringLiteral("Clovis Reyes has a longer name than the header");
  table.setItem(0, 0, new QTableWidgetItem(name));
  table.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
  table.resize(550, 120);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));

  table.viewport()->grab();
  QCOMPARE(style.capturedText, name);
  QCOMPARE(table.horizontalScrollBar()->maximum(), 0);
}

void TableWidgetTest::contentSizedHeaderPaintsItsFullLabel_data() {
  QTest::addColumn<bool>("sorted");
  QTest::newRow("label") << false;
  QTest::newRow("label-and-sort-arrow") << true;
}

void TableWidgetTest::contentSizedHeaderPaintsItsFullLabel() {
  QFETCH(bool, sorted);
  CommonUi::installProxyStyle(qApp);
  CommonUi::TableWidget table(0, 1);
  table.setHorizontalHeaderLabels({QStringLiteral("Score")});
  auto *header = table.horizontalHeader();
  header->setMinimumSectionSize(1);
  header->setSortIndicator(0, Qt::AscendingOrder);
  header->setSortIndicatorShown(sorted);
  header->setSectionResizeMode(QHeaderView::ResizeToContents);
  table.resize(300, 120);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));

  const auto inkPixels = [header] {
    const QImage image = header->grab(QRect(0, 0, header->sectionSize(0), header->height())).toImage();
    const int surface = qGray(CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface).rgb());
    const int text = qGray(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText).rgb());
    const int threshold = (surface + text) / 2;
    int ink = 0;
    for (int y = 0; y < image.height(); ++y) {
      for (int x = 0; x < image.width(); ++x) {
        if (qGray(image.pixel(x, y)) > threshold) {
          ++ink;
        }
      }
    }
    return ink;
  };
  const int compactWidth = table.columnWidth(0);
  const int compactInk = inkPixels();
  header->setSectionResizeMode(QHeaderView::Fixed);
  table.setColumnWidth(0, compactWidth + 100);
  const int wideInk = inkPixels();

  QVERIFY(wideInk > 0);
  QCOMPARE(compactInk, wideInk);
}

void TableWidgetTest::contentSizedActionsFitWhenTheSplitterMoves_data() {
  QTest::addColumn<bool>("grid");
  QTest::addColumn<int>("rows");
  QTest::newRow("borderless") << false << 2;
  QTest::newRow("grid-lines") << true << 2;
  QTest::newRow("with-vertical-scrollbar") << false << 16;
}

void TableWidgetTest::contentSizedActionsFitWhenTheSplitterMoves() {
  QFETCH(bool, grid);
  QFETCH(int, rows);
  CommonUi::installProxyStyle(qApp);
  QSplitter splitter(Qt::Horizontal);
  auto *table = new CommonUi::TableWidget(rows, 3, &splitter);
  splitter.addWidget(table);
  splitter.addWidget(new QWidget(&splitter));
  splitter.setChildrenCollapsible(false);
  table->setHorizontalHeaderLabels({QStringLiteral("Title"), QStringLiteral("Type"),
                                    QStringLiteral("Actions")});
  table->setShowGrid(grid);
  table->setColumnWidth(1, 80);
  table->horizontalHeader()->setMinimumSectionSize(64);
  table->setFlexColumn(0);
  CommonUi::configureTableActionColumn(table, 2);
  table->verticalHeader()->setMinimumSectionSize(26);
  table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);

  const auto setActions = [table](int row, const QStringList &labels) {
    QList<CommonUi::TableCellAction> actions;
    for (const QString &label : labels) {
      CommonUi::TableCellAction action;
      action.text = label;
      actions.append(action);
    }
    CommonUi::setTableActionCell(table, row, 2, actions);
    return table->cellWidget(row, 2);
  };
  QWidget *add = setActions(0, {QStringLiteral("Add")});
  const int lastRow = rows - 1;
  QWidget *view = setActions(lastRow, {QStringLiteral("Play"), QStringLiteral("View")});
  splitter.resize(850, 200);
  splitter.setSizes({500, 350});
  splitter.show();
  QVERIFY(QTest::qWaitForWindowExposed(&splitter));

  const auto actionsFit = [](const QWidget *cell) {
    const auto buttons = cell->findChildren<QPushButton *>(Qt::FindDirectChildrenOnly);
    return !buttons.isEmpty() && std::all_of(buttons.cbegin(), buttons.cend(), [cell](const QPushButton *button) {
      return cell->rect().contains(button->geometry()) && button->width() >= button->sizeHint().width();
    });
  };
  QTRY_COMPARE(table->horizontalScrollBar()->maximum(), 0);
  QCOMPARE(table->verticalScrollBar()->maximum() > 0, rows > 2);
  QVERIFY(table->rowHeight(0) >= 26);
  QTRY_VERIFY(actionsFit(add));
  QTRY_VERIFY(actionsFit(view));
  const int actionsWidth = table->columnWidth(2);
  const int titleWidth = table->columnWidth(0);
  QSignalSpy resized(table->horizontalHeader(), &QHeaderView::sectionResized);

  splitter.setSizes({390, 460});
  QTRY_VERIFY(table->columnWidth(0) < titleWidth);
  QTRY_COMPARE(table->horizontalHeader()->length(), table->viewport()->width());
  splitter.setSizes({500, 350});
  QTRY_COMPARE(table->columnWidth(0), titleWidth);
  for (const auto &event : resized) {
    QVERIFY2(event.at(0).toInt() != 2, "the Actions section changed width during a splitter resize");
  }
  QCOMPARE(table->columnWidth(2), actionsWidth);
  QVERIFY(actionsFit(view));

  table->hideColumn(1);
  QTRY_VERIFY(table->columnWidth(0) > titleWidth);
  QCOMPARE(table->columnWidth(2), actionsWidth);
  table->showColumn(1);
  QTRY_COMPARE(table->columnWidth(0), titleWidth);

  view = setActions(lastRow, {QStringLiteral("View the entire watch history")});
  QTRY_VERIFY_WITH_TIMEOUT(table->columnWidth(2) > actionsWidth, 1000);
  QTRY_VERIFY(actionsFit(view));
  const int expandedActionsWidth = table->columnWidth(2);

  const int narrow = table->columnWidth(1) + table->columnWidth(2) + 24;
  splitter.setSizes({narrow, splitter.sizes().at(0) + splitter.sizes().at(1) - narrow});
  QTRY_VERIFY(table->horizontalScrollBar()->maximum() > 0);
  QCOMPARE(table->columnWidth(0), table->horizontalHeader()->minimumSectionSize());
  QVERIFY(actionsFit(view));
  const QModelIndex lastActions = table->model()->index(lastRow, 2);
  table->scrollTo(lastActions);
  QTRY_VERIFY(table->viewport()->rect().contains(table->visualRect(lastActions)));

  view = setActions(lastRow, {QStringLiteral("View")});
  QTRY_VERIFY_WITH_TIMEOUT(table->columnWidth(2) < expandedActionsWidth, 1000);
  QTRY_VERIFY(actionsFit(view));

  const int normalRowHeight = table->rowHeight(lastRow);
  auto *title = new QTableWidgetItem(QStringLiteral("Featured"));
  QFont largerText = table->font();
  largerText.setPixelSize(normalRowHeight * 2);
  title->setFont(largerText);
  table->setItem(lastRow, 0, title);
  QTRY_VERIFY(table->rowHeight(lastRow) > normalRowHeight);
  QTRY_VERIFY(actionsFit(view));
}

void TableWidgetTest::reorderDropAdjustsForRemovedRow() {
  TableFixture fx;
  fx.table.enableRowReordering(kMimeType);
  QVERIFY(fx.table.rowReorderingEnabled());

  // Row 1 onto the upper half of row 0: gap 0, destination 0.
  QPoint top = fx.rowCenter(0);
  top.setY(fx.table.visualRect(fx.table.model()->index(0, 0)).top() + 2);
  fx.drop(1, top, 1, 0);

  // Row 0 onto the lower half of row 2: gap 3, minus the removed row = 2.
  QPoint bottom = fx.rowCenter(2);
  bottom.setY(fx.table.visualRect(fx.table.model()->index(2, 0)).bottom() - 2);
  fx.drop(0, bottom, 0, 2);

  // Past the last row means the end: gap 4, destination 3.
  fx.drop(0, QPoint(10, fx.table.viewport()->height() - 1), 0, 3);
}

void TableWidgetTest::reorderOntoItselfDoesNothing() {
  TableFixture fx;
  fx.table.enableRowReordering(kMimeType);
  // Lower half of the source row: gap source+1, destination == source.
  QPoint bottom = fx.rowCenter(1);
  bottom.setY(fx.table.visualRect(fx.table.model()->index(1, 0)).bottom() - 2);
  fx.drop(1, bottom, -1, -1);
}

void TableWidgetTest::pathReorderReadsRowsAfterSortReset() {
  PathReorderTable table(4, 2);
  for (int row = 0; row < table.rowCount(); ++row) {
    table.setItem(row, 0, new QTableWidgetItem(QStringLiteral("r%1").arg(row)));
    table.setItem(row, 1, new QTableWidgetItem(QStringLiteral("/music/%1.mp3").arg(row)));
    table.setRowHeight(row, 24);
  }
  table.resize(300, 200);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));
  table.enablePathReorder(QStringLiteral("application/x-test-paths"));

  table.selectionModel()->select(table.model()->index(0, 0),
                                 QItemSelectionModel::ClearAndSelect |
                                     QItemSelectionModel::Rows);
  table.selectionModel()->select(table.model()->index(1, 0),
                                 QItemSelectionModel::Select | QItemSelectionModel::Rows);

  QList<int> resolvedRows;
  // Returning empty stops startDrag before it opens a drag, but the resolver
  // call itself is exactly what the ordering fix controls.
  table.setRowPathResolver([&resolvedRows](int row) {
    resolvedRows.append(row);
    return QString();
  });

  // Simulates the caller restoring the stored order in response to reorderStarted():
  // the selected rows move from 0,1 to 2,3. Reading them before the signal would
  // resolve the old rows; reading after it resolves the new ones.
  connect(&table, &CommonUi::TableWidget::reorderStarted, &table, [&table]() {
    table.selectionModel()->select(table.model()->index(2, 0),
                                   QItemSelectionModel::ClearAndSelect |
                                       QItemSelectionModel::Rows);
    table.selectionModel()->select(table.model()->index(3, 0),
                                   QItemSelectionModel::Select |
                                       QItemSelectionModel::Rows);
  });

  table.startDrag(Qt::MoveAction);

  QCOMPARE(resolvedRows, (QList<int>{2, 3}));
}

void TableWidgetTest::rowDividerUsesAnInsetShadeUnderTheSectionRow() {
  TableFixture fx;
  const QColor dividerColor(QStringLiteral("#262f3e"));
  const QRect sectionRow = fx.table.visualRect(fx.table.model()->index(1, 0));
  const int dividerY = sectionRow.bottom() + 1;

  fx.table.setRowDividerAfterRow(1, dividerColor);
  QImage image = fx.table.viewport()->grab().toImage();
  const QColor center(image.pixel(80, dividerY));
  QVERIFY(center != dividerColor);
  QVERIFY(center != QColor(image.pixel(80, dividerY - 3)));
  QVERIFY(center != QColor(image.pixel(80, dividerY + 3)));

  fx.table.clearRowDividers();
  image = fx.table.viewport()->grab().toImage();
  QVERIFY(QColor(image.pixel(80, dividerY)) != center);
}

void TableWidgetTest::foreignDropIsIgnored() {
  TableFixture fx;
  fx.table.enableRowReordering(kMimeType);
  QMimeData mime;
  mime.setText(QStringLiteral("not a row"));
  QDropEvent event(QPointF(fx.rowCenter(0)), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QSignalSpy spy(&fx.table, &CommonUi::TableWidget::rowReordered);
  QCoreApplication::sendEvent(fx.table.viewport(), &event);
  QCOMPARE(spy.count(), 0);
}

void TableWidgetTest::headerColumnMenuUsesCompactContextMenuTypography() {
  CommonUi::TableWidget table(0, 2);
  table.setHorizontalHeaderLabels({QStringLiteral("Title"), QStringLiteral("Artist")});
  table.resize(420, 180);
  table.enableColumnPersistence(QStringLiteral("common-qt-table-test"),
                                QStringLiteral("header-menu"));
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));

  CommonUi::ContextMenu::ContextMenuBuilder rowMenu(&table);
  QVERIFY(rowMenu.addAction(QStringLiteral("Copy"), []() {}));
  const QFont expectedFont = rowMenu.menu()->font();

  QFont headerMenuFont;
  bool capturedMenu = false;
  QTimer::singleShot(0, &table, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      return;
    }
    headerMenuFont = menu->font();
    capturedMenu = true;
    menu->close();
  });

  QHeaderView *header = table.horizontalHeader();
  const QPoint position(8, header->height() / 2);
  QContextMenuEvent event(QContextMenuEvent::Mouse, position,
                          header->mapToGlobal(position));
  QCoreApplication::sendEvent(header->viewport(), &event);

  QTRY_VERIFY(capturedMenu);
  QCOMPARE(headerMenuFont, expectedFont);
}

void TableWidgetTest::columnPersistenceRoundTrips() {
  CommonUi::TableWidget first(2, 3);
  first.setHorizontalHeaderLabels({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")});
  first.enableColumnPersistence(QStringLiteral("common-qt-table-test"), QStringLiteral("first"),
                                0);
  QVERIFY(first.columnPersistenceEnabled());

  first.setColumnWidth(1, 123);
  first.setColumnHidden(2, true);
  first.columnPersistence()->save();

  CommonUi::TableWidget second(0, 3);
  second.setHorizontalHeaderLabels(
      {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")});
  second.enableColumnPersistence(QStringLiteral("common-qt-table-test"), QStringLiteral("first"),
                                 0);

  QCOMPARE(second.columnWidth(1), 123);
  QVERIFY(second.isColumnHidden(2));
}

void TableWidgetTest::columnPersistenceReconcilesAColumnCountChange() {
  CommonUi::TableWidget three(0, 3);
  three.setHorizontalHeaderLabels(
      {QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")});
  three.enableColumnPersistence(QStringLiteral("common-qt-table-test"), QStringLiteral("grown"),
                                0);
  three.setColumnWidth(1, 77);
  three.setColumnHidden(2, true);
  three.columnPersistence()->save();

  // A table that gained a column cannot read the stored blob; the new column
  // must be visible and the defaults apply instead of a half-stale layout.
  CommonUi::TableWidget four(0, 4);
  four.setHorizontalHeaderLabels({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C"),
                                  QStringLiteral("D")});
  four.enableColumnPersistence(QStringLiteral("common-qt-table-test"), QStringLiteral("grown"),
                               0);
  QVERIFY(!four.isColumnHidden(3));
  QVERIFY(!four.isColumnHidden(2));
}

void TableWidgetTest::columnPersistenceFollowsTheLastVisibleColumn() {
  QTableView view;
  QStandardItemModel model(0, 4);
  for (int column = 0; column < 4; ++column) {
    model.setHeaderData(column, Qt::Horizontal, QStringLiteral("Column %1").arg(column));
  }
  view.setModel(&model);
  view.resize(900, 300);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  for (int column = 0; column < 4; ++column) {
    view.setColumnWidth(column, 100);
  }

  CommonUi::ColumnPersistence persistence(&view, QStringLiteral("common-qt-table-test"),
                                          QStringLiteral("flex"));
  persistence.setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
  // A viewport resize is what re-runs the flex arithmetic.
  view.resize(902, 300);

  // The rightmost visible column absorbs the leftover width.
  QTRY_VERIFY_WITH_TIMEOUT(view.columnWidth(3) > 100, 1000);

  view.setColumnHidden(3, true);
  view.resize(904, 300);
  QTRY_VERIFY_WITH_TIMEOUT(view.columnWidth(2) > 100, 1000);
}

void TableWidgetTest::columnPersistencePreservesHiddenWidthAndSkipsNoOpSaves() {
  const QString app = QStringLiteral("common-qt-table-test");
  const QString key = QStringLiteral("noop-save");
  const QString path = CommonUi::JsonStore::hostConfigPath(app, QStringLiteral("table_columns.json"));

  QStandardItemModel model1(0, 4);
  QTableView view1;
  view1.setModel(&model1);
  view1.setColumnWidth(1, 145);
  view1.setColumnWidth(2, 175);
  CommonUi::ColumnPersistence p1(&view1, app, key);
  p1.setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
  p1.restore();
  p1.setColumnVisible(2, false);
  p1.save();

  const QDateTime past = QDateTime::currentDateTime().addSecs(-60);
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, past));
  const QDateTime mtimeBefore = QFileInfo(path).lastModified();
  QFile fileBefore(path);
  QVERIFY(fileBefore.open(QIODevice::ReadOnly));
  const QByteArray bytesBefore = fileBefore.readAll();

  QStandardItemModel model2(0, 4);
  QTableView view2;
  view2.setModel(&model2);
  view2.resize(700, 200);
  CommonUi::ColumnPersistence p2(&view2, app, key);
  p2.setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
  p2.restore();

  QVERIFY(p2.restoredFromState());
  QCOMPARE(view2.columnWidth(1), 145);
  QVERIFY(view2.isColumnHidden(2));

  // Resizing the window (which only moves the flex column) and no-op visibility
  // calls must not rewrite the stored layout.
  view2.resize(900, 200);
  QCoreApplication::processEvents();
  p2.setColumnVisible(2, false);
  p2.setColumnVisible(1, true);
  p2.save();

  QFileInfo afterNoOp(path);
  QCOMPARE(afterNoOp.lastModified(), mtimeBefore);
  QFile fileAfterNoOp(path);
  QVERIFY(fileAfterNoOp.open(QIODevice::ReadOnly));
  QCOMPARE(fileAfterNoOp.readAll(), bytesBefore);

  // Unhiding restores the pre-hidden width and marks the layout dirty.
  p2.setColumnVisible(2, true);
  QCOMPARE(view2.columnWidth(2), 175);
  p2.save();
  QVERIFY(QFileInfo(path).lastModified() > mtimeBefore);
}

void TableWidgetTest::columnPersistenceKeepsLegacyHeaderUntouchedUntilChanged() {
  const QString app = QStringLiteral("common-qt-table-test");
  const QString key = QStringLiteral("legacy");
  const QString path = CommonUi::JsonStore::hostConfigPath(app, QStringLiteral("table_columns.json"));

  QStandardItemModel legacyModel(0, 3);
  QTableView legacyView;
  legacyView.setModel(&legacyModel);
  legacyView.setColumnWidth(0, 111);
  legacyView.setColumnWidth(1, 137);
  legacyView.setColumnHidden(1, true);

  QJsonObject legacyEntry;
  legacyEntry.insert(QStringLiteral("columnCount"), 3);
  legacyEntry.insert(QStringLiteral("header"),
                     QString::fromLatin1(legacyView.horizontalHeader()->saveState().toBase64()));
  QVERIFY(CommonUi::JsonStore::update(path, [&key, &legacyEntry](QJsonObject &root) {
    root.insert(key, legacyEntry);
  }));

  const QDateTime past = QDateTime::currentDateTime().addSecs(-60);
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, past));
  const QDateTime mtimeBefore = QFileInfo(path).lastModified();
  QFile fileBefore(path);
  QVERIFY(fileBefore.open(QIODevice::ReadOnly));
  const QByteArray bytesBefore = fileBefore.readAll();

  QStandardItemModel model(0, 3);
  QTableView view;
  view.setModel(&model);
  CommonUi::ColumnPersistence p(&view, app, key);
  p.setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
  p.restore();

  QVERIFY(p.restoredFromState());
  QCOMPARE(view.columnWidth(0), 111);
  QVERIFY(view.isColumnHidden(1));

  p.save();
  QCOMPARE(QFileInfo(path).lastModified(), mtimeBefore);
  QFile fileAfterNoOp(path);
  QVERIFY(fileAfterNoOp.open(QIODevice::ReadOnly));
  QCOMPARE(fileAfterNoOp.readAll(), bytesBefore);

  // Once a column changes, saving switches to deterministic fields and still keeps
  // the pre-hidden width of column 1.
  view.setColumnWidth(0, 155);
  p.save();

  const QJsonObject saved = CommonUi::JsonStore::read(path).value(key).toObject();
  QVERIFY(!saved.contains(QStringLiteral("header")));
  QVERIFY(saved.contains(QStringLiteral("widths")));
  QVERIFY(saved.contains(QStringLiteral("order")));
  QVERIFY(saved.contains(QStringLiteral("hidden")));

  QStandardItemModel model2(0, 3);
  // A QStandardItemModel reports the section number unless it is given labels.
  model2.setHorizontalHeaderLabels({QStringLiteral("Alpha"), QStringLiteral("Beta"),
                                    QStringLiteral("Gamma")});
  QTableView view2;
  view2.setModel(&model2);
  CommonUi::ColumnPersistence p2(&view2, app, key);
  p2.setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
  p2.restore();
  QCOMPARE(view2.columnWidth(0), 155);
  QVERIFY(view2.isColumnHidden(1));
  p2.setColumnVisible(1, true);
  QCOMPARE(view2.columnWidth(1), 137);

  p2.setColumnLabels({{1, QStringLiteral("Custom Label")}});
  QCOMPARE(p2.columnLabel(1), QStringLiteral("Custom Label"));
  QCOMPARE(p2.columnLabel(0), QStringLiteral("Alpha"));
}

void TableWidgetTest::tableHeaderRemainsSquareNearSplitter() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::installProxyStyle(qApp);

  CommonUi::TableWidget standalone(1, 1);
  standalone.horizontalHeader()->setStretchLastSection(true);
  standalone.resize(240, 150);
  standalone.show();
  QVERIFY(QTest::qWaitForWindowExposed(&standalone));
  QVERIFY(standalone.horizontalHeader()->mask().isEmpty());
  const QImage header = standalone.horizontalHeader()->grab().toImage();
  QCOMPARE(header.pixelColor(0, 0), header.pixelColor(header.width() / 2, 0));
  QCOMPARE(header.pixelColor(header.width() - 1, 0), header.pixelColor(header.width() / 2, 0));
  standalone.hide();

  CommonUi::GripSplitter splitter(Qt::Horizontal);
  auto *table = new CommonUi::TableWidget(1, 1, &splitter);
  table->horizontalHeader()->setStretchLastSection(true);
  auto *neighbor = new QWidget(&splitter);
  splitter.addWidget(table);
  splitter.addWidget(neighbor);
  splitter.resize(420, 180);
  splitter.show();
  QVERIFY(QTest::qWaitForWindowExposed(&splitter));
  QCOMPARE(CommonUi::splitterContactEdges(table), Qt::Edges(Qt::RightEdge));

  QVERIFY(table->horizontalHeader()->mask().isEmpty());
  const QImage splitHeader = table->horizontalHeader()->grab().toImage();
  QCOMPARE(splitHeader.pixelColor(0, 0), splitHeader.pixelColor(splitHeader.width() / 2, 0));
  QCOMPARE(splitHeader.pixelColor(splitHeader.width() - 1, 0),
           splitHeader.pixelColor(splitHeader.width() / 2, 0));
}

QTEST_MAIN(TableWidgetTest)
#include "table_widget_test.moc"
