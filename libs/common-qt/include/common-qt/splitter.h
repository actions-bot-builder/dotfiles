#pragma once

#include <QSplitter>

class QPainter;

namespace CommonUi {

/// Shared grip look: transparent background, centered divider line, three accent dots.
/// `orientation` is the splitter's: Horizontal = vertical line between side-by-side panes.
/// Same paint used by standalone resize grips (ResizableTextEdit).
void paintSplitterGrip(QPainter &painter, const QRect &rect, Qt::Orientation orientation);

/// Edges of a widget that directly meet a visible grip in an ancestor splitter.
Qt::Edges splitterContactEdges(const QWidget *widget);

class GripSplitter : public QSplitter {
public:
  explicit GripSplitter(Qt::Orientation orientation, QWidget *parent = nullptr);

  /// False keeps the drag area but paints no grip. Field splitters that sit
  /// inside a widget and only split off a compact add row use this: the tab's
  /// own field splitter already owns the grippable boundary there, and two
  /// dotted grips a few pixels apart read as a stray divider.
  void setGripVisible(bool visible);
  bool isGripVisible() const { return m_gripVisible; }

protected:
  QSplitterHandle *createHandle() override;

private:
  bool m_gripVisible = true;
};

}
