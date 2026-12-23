#include "common-qt/inline_completer.h"

#include <common-qt/theme.h>

#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMargins>
#include <QPalette>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QWidget>

namespace CommonUi {

namespace {
void separateUndoStep(QLineEdit *edit) {
  // Moving the caret closes Qt's current undo group. Keep the temporary
  // move out of cursorPositionChanged so observers see only the real edit.
  const int position = edit->cursorPosition();
  const QSignalBlocker blocker(edit);
  edit->setCursorPosition(position == 0 ? edit->text().length() : 0);
  edit->setCursorPosition(position);
}
}

InlineCompleter::InlineCompleter(QObject *parent) : QObject(parent) {}

InlineCompleter::~InlineCompleter() {
  if (m_edit) {
    m_edit->removeEventFilter(this);
    m_edit->setProperty(StyleProperties::HasInlineSuggestion, QVariant());
  }
}

void InlineCompleter::attachTo(QLineEdit *edit) {
  if (m_edit == edit) {
    return;
  }
  if (m_edit) {
    m_edit->removeEventFilter(this);
    m_edit->setProperty(StyleProperties::HasInlineSuggestion, QVariant());
    disconnect(m_edit, nullptr, this, nullptr);
  }
  m_edit = edit;
  if (m_edit) {
    m_edit->installEventFilter(this);
    // The line edit is usually this completer's parent, so it is deleted from
    // QObject's destructor after the QLineEdit part is gone. Clear the pointer
    // while it is still a QLineEdit; checking it later would downcast a QWidget.
    connect(m_edit, &QObject::destroyed, this, [this] { m_edit = nullptr; });
    connect(m_edit, &QLineEdit::textChanged, this, [this]() { updateSuggestion(); });
    connect(m_edit, &QLineEdit::cursorPositionChanged, this,
            [this](int, int) { updateSuggestion(); });
  }
  updateSuggestion();
}

QLineEdit *InlineCompleter::lineEdit() const { return m_edit; }

void InlineCompleter::setProvider(Provider provider) {
  m_provider = std::move(provider);
  updateSuggestion();
}

void InlineCompleter::setPrefixCandidates(const QStringList &candidates,
                                          Qt::CaseSensitivity sensitivity) {
  setProvider([candidates, sensitivity](const QString &text, int) {
    return matchPrefixList(text, candidates, sensitivity);
  });
}

InlineCompleter::Suggestion InlineCompleter::matchPrefixList(
    const QString &prefix, const QStringList &candidates, Qt::CaseSensitivity sensitivity) {
  if (prefix.isEmpty()) {
    return {};
  }
  for (const QString &candidate : candidates) {
    if (candidate.compare(prefix, sensitivity) == 0) {
      return {};
    }
  }
  QString best;
  for (const QString &candidate : candidates) {
    if (candidate.size() <= prefix.size() || !candidate.startsWith(prefix, sensitivity)) {
      continue;
    }
    if (best.isEmpty() || candidate.size() < best.size() ||
        (candidate.size() == best.size() && candidate.compare(best, Qt::CaseInsensitive) < 0)) {
      best = candidate;
    }
  }
  if (best.isEmpty()) {
    return {};
  }
  return {best, best.mid(prefix.size())};
}

bool InlineCompleter::hasActiveSuggestion(const QWidget *widget) {
  return widget && widget->property(StyleProperties::HasInlineSuggestion).toBool();
}

void InlineCompleter::acceptSuggestion() {
  const QPointer<QLineEdit> edit = m_edit;
  if (m_suggestion.isEmpty() || !edit || edit->isReadOnly() ||
      edit->echoMode() != QLineEdit::Normal) {
    return;
  }
  const QString before = edit->text();
  QString insertion = m_suggestion;
  if (insertion == before) {
    return;
  }

  // Use QLineEdit's edit history so typing and paste stay undoable. A
  // replacement starts its own step in Qt, while an append needs a boundary.
  if (!edit->hasSelectedText() && insertion.startsWith(before)) {
    separateUndoStep(edit);
    insertion.remove(0, before.length());
  } else {
    const QSignalBlocker blocker(edit);
    edit->selectAll();
  }
  const QPointer<InlineCompleter> self(this);
  edit->insert(insertion);
  if (!self || !edit) {
    return;
  }
  const QString after = edit->text();
  if (after != before) {
    separateUndoStep(edit);
    emit suggestionAccepted(after);
  }
}

void InlineCompleter::updateSuggestion() {
  m_suggestion.clear();
  m_completionSuffix.clear();
  if (!m_edit) {
    return;
  }
  const QString current = m_edit->text();
  const bool editable = !m_edit->isReadOnly() && m_edit->echoMode() == QLineEdit::Normal;
  if (editable && m_provider && !current.isEmpty() &&
      m_edit->cursorPosition() == current.length()) {
    const Suggestion next = m_provider(current, m_edit->cursorPosition());
    if (next.isValid()) {
      m_suggestion = next.fullText;
      m_completionSuffix = next.suffix;
    }
  }
  m_edit->setProperty(StyleProperties::HasInlineSuggestion, hasSuggestion());
  m_edit->update();
}

bool InlineCompleter::eventFilter(QObject *watched, QEvent *event) {
  // Check the event type before touching m_edit: a widget receives events while
  // its derived part is already destroyed, and comparing a QPointer<QLineEdit>
  // downcasts an object whose dynamic type is then only QWidget.
  const QEvent::Type type = event->type();
  if (type != QEvent::Paint && type != QEvent::KeyPress &&
      type != QEvent::ShortcutOverride) {
    return QObject::eventFilter(watched, event);
  }
  if (!m_edit || watched != m_edit) {
    return QObject::eventFilter(watched, event);
  }

  if (type == QEvent::Paint && !m_painting) {
    m_painting = true;
    QCoreApplication::sendEvent(m_edit, event);
    m_painting = false;
    paintSuffix();
    return true;
  }

  const bool keyPress = type == QEvent::KeyPress;
  if (keyPress || type == QEvent::ShortcutOverride) {
    const auto *key = static_cast<QKeyEvent *>(event);
    // Some platform keymaps only bind Ctrl+Y to Qt's standard redo action.
    if (key->key() == Qt::Key_Z &&
        key->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier) &&
        m_edit->isRedoAvailable()) {
      if (keyPress) {
        m_edit->redo();
      }
      event->accept();
      return true;
    }
    if ((key->key() == Qt::Key_Tab || (keyPress && key->key() == Qt::Key_Right)) &&
        key->modifiers() == Qt::NoModifier && hasSuggestion() &&
        !QApplication::activePopupWidget()) {
      if (keyPress) {
        acceptSuggestion();
      }
      event->accept();
      return true;
    }
  }

  return QObject::eventFilter(watched, event);
}

void InlineCompleter::paintSuffix() {
  if (!m_edit || m_completionSuffix.isEmpty() || !m_edit->hasFocus()) {
    return;
  }
  const QString typed = m_edit->text();
  if (typed.isEmpty() || m_edit->cursorPosition() != typed.length()) {
    return;
  }

  QStyleOptionFrame option;
  option.initFrom(m_edit);
  option.rect = m_edit->contentsRect();
  option.lineWidth = m_edit->hasFrame()
      ? m_edit->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, m_edit)
      : 0;
  option.midLineWidth = 0;
  option.state |= QStyle::State_Sunken;
  option.features = QStyleOptionFrame::None;

  QRect textRect = m_edit->style()->subElementRect(QStyle::SE_LineEditContents, &option, m_edit);
  if (!textRect.isValid() || textRect.isEmpty()) {
    return;
  }
  const QMargins margins = m_edit->textMargins();
  textRect.adjust(margins.left(), margins.top(), -margins.right(), -margins.bottom());

  int leftLimit = textRect.left();
  int rightLimit = textRect.right();
  for (const QWidget *child :
       m_edit->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly)) {
    if (!child->isVisible()) {
      continue;
    }
    if (child->x() > m_edit->width() / 2) {
      rightLimit = qMin(rightLimit, child->x() - 2);
    } else {
      leftLimit = qMax(leftLimit, child->geometry().right() + 2);
    }
  }
  textRect.setLeft(leftLimit);
  textRect.setRight(rightLimit);
  if (!textRect.isValid() || textRect.isEmpty()) {
    return;
  }

  // A regular left-aligned field keeps the original two-pixel gap measured
  // from the typed text. Other alignments (centred, right-aligned, RTL) move
  // the text away from that edge, so they start from the caret instead.
  // cursorRect() is protected on QLineEdit; the input method query reports the
  // same rectangle.
  const QRect caret = m_edit->inputMethodQuery(Qt::ImCursorRectangle).toRect();
  const bool rightToLeft = m_edit->layoutDirection() == Qt::RightToLeft;
  const bool startsAtLeft =
      (m_edit->alignment() & Qt::AlignHorizontal_Mask) == Qt::AlignLeft;
  const bool isCompact =
      m_edit->property(StyleProperties::Compact).toBool() ||
      m_edit->property(StyleProperties::SmallButton).toBool() ||
      styleVariant(m_edit) == StyleVariant::Compact;
  QRect suffixRect = textRect;
  if (!isCompact) {
    suffixRect.translate(0, 1);
  }
  Qt::Alignment alignment = Qt::AlignLeft | Qt::AlignVCenter;
  if (rightToLeft) {
    const int endX = caret.left() - 2;
    if (endX <= textRect.left()) {
      return;
    }
    suffixRect.setRight(endX);
    alignment = Qt::AlignRight | Qt::AlignVCenter;
  } else {
    const int startX = startsAtLeft
                           ? textRect.left() + m_edit->fontMetrics().horizontalAdvance(typed) + 2
                           : caret.left() + 2;
    if (startX >= textRect.right()) {
      return;
    }
    suffixRect.setLeft(startX);
  }

  QPainter painter(m_edit);
  painter.setRenderHint(QPainter::TextAntialiasing, true);
  painter.setFont(m_edit->font());
  painter.setPen(m_edit->palette().color(QPalette::PlaceholderText));
  painter.setClipRect(suffixRect, Qt::IntersectClip);
  painter.drawText(suffixRect, alignment, m_completionSuffix);
}

}
