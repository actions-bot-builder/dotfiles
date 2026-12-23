#include "common-qt/splitter.h"

#include <common-qt/design_tokens.h>
#include <common-qt/style_contract.h>

#include <QPainter>
#include <QSplitterHandle>

namespace CommonUi {

namespace {

class GripSplitterHandle final : public QSplitterHandle {
public:
  GripSplitterHandle(Qt::Orientation orientation, QSplitter *parent)
      : QSplitterHandle(orientation, parent) {
    setCursor(orientation == Qt::Horizontal ? Qt::SplitHCursor : Qt::SplitVCursor);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    const auto *splitter = static_cast<const GripSplitter *>(this->splitter());
    if (splitter && !splitter->isGripVisible()) {
      return;
    }
    QPainter painter(this);
    paintSplitterGrip(painter, rect(), orientation());
  }
};

}
GripSplitter::GripSplitter(Qt::Orientation orientation, QWidget *parent)
    : QSplitter(orientation, parent) {
  setProperty(CommonUi::StyleProperties::GripSplitter, true);
  setHandleWidth(DesignTokens::Card::SplitterHandleWidth);
}

void GripSplitter::setGripVisible(bool visible) {
  m_gripVisible = visible;
  update();
}

QSplitterHandle *GripSplitter::createHandle() {
  return new GripSplitterHandle(orientation(), this);
}

}
