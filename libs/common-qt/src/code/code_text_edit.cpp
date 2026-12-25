#include <common-qt/code_text_edit.h>

#include <common-qt/clipboard.h>
#include <common-qt/find_bar.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QFontMetricsF>
#include <QPainter>
#include <QPaintEvent>
#include <QTextBlock>
#include <QTextCursor>

namespace CommonUi {

namespace {
constexpr int kGutterLeftPadding = 6;
constexpr int kGutterRightPadding = 8;
}
class CodeTextEdit::LineNumberArea final : public QWidget {
public:
  explicit LineNumberArea(CodeTextEdit *editor) : QWidget(editor), m_editor(editor) {
    setObjectName(QStringLiteral("lineNumberArea"));
  }

  QSize sizeHint() const override { return QSize(m_editor->lineNumberAreaWidth(), 0); }

protected:
  void paintEvent(QPaintEvent *event) override { m_editor->paintLineNumbers(event); }

private:
  CodeTextEdit *m_editor = nullptr;
};

CodeTextEdit::CodeTextEdit(QWidget *parent)
    : QPlainTextEdit(parent), m_lineNumberArea(new LineNumberArea(this)) {
  // The code font belongs to the editor, not to each caller: a view that never
  // called applyCodeFont() painted the UI font over its code, and a widget
  // stylesheet's `font-family: monospace` could win over it anyway.
  applyCodeFont(this);
  connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeTextEdit::updateLineNumberAreaWidth);
  connect(this, &QPlainTextEdit::updateRequest, this, &CodeTextEdit::updateLineNumberArea);
  updateLineNumberAreaWidth(0);
}

bool CodeTextEdit::event(QEvent *event) {
  // Claim Ctrl+F while the editor has focus; a window shortcut can otherwise
  // win before the editor opens its find popup.
  if (event->type() == QEvent::ShortcutOverride) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->matches(QKeySequence::Find)) {
      event->accept();
      return true;
    }
    if (keyEvent->matches(QKeySequence::Copy) && textCursor().hasSelection()) {
      event->accept();
      return true;
    }
  }
  return QPlainTextEdit::event(event);
}

void CodeTextEdit::keyPressEvent(QKeyEvent *event) {
  if (event->matches(QKeySequence::Find)) {
    showFindBar();
    event->accept();
    return;
  }
  if (event->matches(QKeySequence::Copy) && textCursor().hasSelection()) {
    QString selected = textCursor().selectedText();
    selected.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
    Clipboard::copyText(selected);
    event->accept();
    return;
  }
  QPlainTextEdit::keyPressEvent(event);
}

void CodeTextEdit::paintEvent(QPaintEvent *event) {
  QPlainTextEdit::paintEvent(event);
  if (!m_whitespaceVisible) {
    return;
  }

  QColor markerColor = themeColor(ColorRole::DimText);
  markerColor.setAlpha(qMin(markerColor.alpha(), 170));
  QPainter painter(viewport());
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(markerColor, 1.0));
  painter.setBrush(markerColor);

  QTextBlock block = firstVisibleBlock();
  while (block.isValid()) {
    const QRectF blockRect = blockBoundingGeometry(block).translated(contentOffset());
    if (blockRect.top() > event->rect().bottom()) {
      break;
    }
    if (block.isVisible() && blockRect.bottom() >= event->rect().top()) {
      const QString text = block.text();
      QTextCursor cursor(block);
      for (int position = 0; position < text.size(); ++position) {
        const QChar character = text.at(position);
        if (character != QLatin1Char(' ') && character != QLatin1Char('\t')) {
          continue;
        }

        cursor.setPosition(block.position() + position);
        const QRect before = cursorRect(cursor);
        cursor.setPosition(block.position() + position + 1);
        const QRect after = cursorRect(cursor);
        const qreal left = before.center().x();
        const qreal right = after.center().x();
        const qreal centerY = (before.center().y() + after.center().y()) / 2.0;
        if (character == QLatin1Char(' ')) {
          painter.drawEllipse(QPointF((left + right) / 2.0, centerY), 1.1, 1.1);
          continue;
        }

        const qreal start = left + 2.0;
        const qreal end = right - 2.0;
        if (end - start < 3.0) {
          painter.drawEllipse(QPointF((left + right) / 2.0, centerY), 1.1, 1.1);
          continue;
        }
        painter.drawLine(QPointF(start, centerY), QPointF(end, centerY));
        painter.drawLine(QPointF(end, centerY), QPointF(end - 3.0, centerY - 2.0));
        painter.drawLine(QPointF(end, centerY), QPointF(end - 3.0, centerY + 2.0));
      }
    }
    block = block.next();
  }
}

FindBar *CodeTextEdit::findBar() {
  if (!m_findBar) {
    m_findBar = new FindBar(this);
    m_findBar->setTarget(this);
  }
  return m_findBar;
}

void CodeTextEdit::showFindBar() {
  findBar()->setTarget(this);
  m_findBar->startSearch();
}

void CodeTextEdit::hideFindBar() {
  if (m_findBar) {
    m_findBar->stopSearch();
  }
}

QWidget *CodeTextEdit::lineNumberArea() const {
  return m_lineNumberArea;
}

void CodeTextEdit::setLineNumbersVisible(bool visible) {
  if (m_lineNumbersVisible == visible) {
    return;
  }
  m_lineNumbersVisible = visible;
  m_lineNumberArea->setVisible(visible);
  updateLineNumberAreaWidth(0);
}

void CodeTextEdit::setWhitespaceVisible(bool visible) {
  if (m_whitespaceVisible == visible) {
    return;
  }
  m_whitespaceVisible = visible;
  viewport()->update();
}

QFont CodeTextEdit::lineNumberFont() const {
  QFont numFont = font();
  if (numFont.pixelSize() > 0) {
    numFont.setPixelSize(qMax(8, qRound(numFont.pixelSize() * 0.78)));
  } else if (numFont.pointSizeF() > 0.0) {
    numFont.setPointSizeF(qMax(6.5, numFont.pointSizeF() * 0.78));
  } else {
    numFont.setPixelSize(10);
  }
  return numFont;
}

int CodeTextEdit::lineNumberAreaWidth() const {
  if (!m_lineNumbersVisible) {
    return 0;
  }
  int digits = 1;
  int max = qMax(1, blockCount());
  while (max >= 10) {
    max /= 10;
    ++digits;
  }
  const int digitCount = qMax(2, digits);
  const QFontMetrics metrics(lineNumberFont());
  return kGutterLeftPadding + metrics.horizontalAdvance(QLatin1Char('9')) * digitCount +
         kGutterRightPadding;
}

void CodeTextEdit::updateLineNumberAreaWidth(int) {
  setViewportMargins(lineNumberAreaWidth(), 0, 0, 0);
  updateLineNumberAreaGeometry();
}

void CodeTextEdit::updateLineNumberAreaGeometry() {
  const int width = lineNumberAreaWidth();
  const QRect vp = viewport()->geometry();
  m_lineNumberArea->setGeometry(QRect(vp.left() - width, vp.top(), width, vp.height()));
}

void CodeTextEdit::updateLineNumberArea(const QRect &rect, int dy) {
  if (dy != 0) {
    m_lineNumberArea->scroll(0, dy);
  } else {
    m_lineNumberArea->update(0, rect.y(), m_lineNumberArea->width(), rect.height());
  }
  if (rect.contains(viewport()->rect())) {
    updateLineNumberAreaWidth(0);
  }
}

void CodeTextEdit::resizeEvent(QResizeEvent *event) {
  QPlainTextEdit::resizeEvent(event);
  updateLineNumberAreaGeometry();
}

void CodeTextEdit::showEvent(QShowEvent *event) {
  QPlainTextEdit::showEvent(event);
  updateLineNumberAreaWidth(0);
}

void CodeTextEdit::changeEvent(QEvent *event) {
  QPlainTextEdit::changeEvent(event);
  if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
    updateLineNumberAreaWidth(0);
    if (event->type() == QEvent::FontChange) {
      setTabStopDistance(QFontMetricsF(font()).horizontalAdvance(QLatin1Char(' ')) * 3.0);
    }
  }
}

void CodeTextEdit::paintLineNumbers(QPaintEvent *event) {
  QPainter painter(m_lineNumberArea);
  painter.fillRect(event->rect(), themeColor(ColorRole::Surface));

  const int gutterWidth = m_lineNumberArea->width();
  painter.setPen(themeColor(ColorRole::BorderSubtle));
  painter.drawLine(gutterWidth - 1, event->rect().top(), gutterWidth - 1, event->rect().bottom());

  QTextBlock block = firstVisibleBlock();
  int blockNumber = block.blockNumber();
  int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
  int bottom = top + qRound(blockBoundingRect(block).height());

  painter.setFont(lineNumberFont());
  painter.setPen(themeColor(ColorRole::DimText));
  const int lineHeight = fontMetrics().height();

  while (block.isValid() && top <= event->rect().bottom()) {
    if (block.isVisible() && bottom >= event->rect().top()) {
      const QString number = QString::number(blockNumber + 1);
      painter.drawText(0, top, gutterWidth - kGutterRightPadding, lineHeight,
                       Qt::AlignRight | Qt::AlignVCenter, number);
    }
    block = block.next();
    top = bottom;
    bottom = top + qRound(blockBoundingRect(block).height());
    ++blockNumber;
  }
}

}
