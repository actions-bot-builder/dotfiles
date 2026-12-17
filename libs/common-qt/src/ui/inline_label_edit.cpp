#include <common-qt/inline_label_edit.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QFocusEvent>
#include <QStackedLayout>
#include <QStyleOptionFrame>

namespace CommonUi {

namespace {

constexpr int kEditorSideSlack = 4;

/// Horizontal space the style leaves between a QLineEdit's edge and its text.
///
/// The editor's content inset is the style's to decide (the shared style keeps
/// a wider one than QCommonStyle does), so sizing an editor around a guessed
/// padding is what clipped a long title at both ends. The inset is constant for
/// a given height, which is why a wide probe rect measures it without depending
/// on the width the editor happens to have right now.
int editorTextInset(const QLineEdit *editor) {
  const QStyle *style = editor->style();
  if (!style) {
    return 0;
  }
  QStyleOptionFrame option;
  option.initFrom(editor);
  option.lineWidth = style->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, editor);
  option.midLineWidth = 0;
  option.rect = QRect(0, 0, 1000, editor->height());
  const QRect contents = style->subElementRect(QStyle::SE_LineEditContents, &option, editor);
  return qMax(0, option.rect.width() - contents.width());
}

}

InlineLabelEdit::InlineLabelEdit(QWidget *parent) : QWidget(parent) {
  m_stack = new QStackedLayout(this);
  m_stack->setContentsMargins(0, 0, 0, 0);

  m_label = new QLabel(this);
  m_label->setWordWrap(true);
  m_label->setTextInteractionFlags(Qt::TextSelectableByMouse);
  m_stack->addWidget(m_label);

  m_editor = new QLineEdit(this);
  m_editor->setProperty(StyleProperties::TightTextInset, true);
  m_editor->installEventFilter(this);
  connect(m_editor, &QLineEdit::textChanged, this, [this]() { updateGeometry(); });
  m_stack->addWidget(m_editor);

  showLabel();
}

QSize InlineLabelEdit::sizeHint() const {
  const QString current = text();
  const QString shown = current.isEmpty() ? m_editor->placeholderText() : current;
  if (isEditing()) {
    // The text plus whatever the style reserves beside it: the field then fits
    // the title instead of showing its first and last glyphs cut away.
    const QFontMetrics metrics = m_editor->fontMetrics();
    return QSize(metrics.horizontalAdvance(shown) + editorTextInset(m_editor) +
             2 * scalePx(kEditorSideSlack),
                 m_editor->sizeHint().height());
  }
  // A label wraps, so it only needs a little slack beyond the text itself.
  return QSize(m_label->fontMetrics().horizontalAdvance(shown) + 4,
               m_label->sizeHint().height());
}

QSize InlineLabelEdit::minimumSizeHint() const {
  // The preferred width above is the full title; the minimum stays free so a
  // panel narrower than a very long title squeezes the widget (the label wraps,
  // the editor scrolls) instead of pushing the rest of the row off the panel.
  return QSize(0, sizeHint().height());
}

void InlineLabelEdit::setText(const QString &text) {
  if (isEditing()) {
    m_editor->setText(text);
  } else {
    m_label->setText(text);
  }
  updateGeometry();
}

QString InlineLabelEdit::text() const {
  return isEditing() ? m_editor->text() : m_label->text();
}

void InlineLabelEdit::setPlaceholderText(const QString &text) {
  m_editor->setPlaceholderText(text);
}

bool InlineLabelEdit::isEditing() const { return m_stack->currentWidget() == m_editor; }

void InlineLabelEdit::beginEdit() {
  if (isEditing()) {
    return;
  }
  m_editor->setText(m_label->text());
  m_stack->setCurrentWidget(m_editor);
  m_editor->show();
  updateGeometry();
  qApp->installEventFilter(this);
  m_editor->setFocus(Qt::OtherFocusReason);
  m_editor->selectAll();
  emit editStarted();
}

void InlineLabelEdit::commit() {
  if (!isEditing()) {
    return;
  }
  const QString value = m_editor->text();
  m_label->setText(value);
  showLabel();
  emit editFinished(value);
}

void InlineLabelEdit::cancel() {
  if (!isEditing()) {
    return;
  }
  showLabel();
  emit cancelled();
}

void InlineLabelEdit::showLabel() {
  if (qApp) {
    qApp->removeEventFilter(this);
  }
  m_switching = true;
  m_stack->setCurrentWidget(m_label);
  m_label->show();
  updateGeometry();
  m_switching = false;
}

bool InlineLabelEdit::eventFilter(QObject *watched, QEvent *event) {
  if (m_switching) {
    return QWidget::eventFilter(watched, event);
  }
  if (watched == m_editor) {
    if (event->type() == QEvent::KeyPress) {
      auto *keyEvent = static_cast<QKeyEvent *>(event);
      if (keyEvent->key() == Qt::Key_Escape) {
        cancel();
        return true;
      }
      if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
        commit();
        return true;
      }
    } else if (event->type() == QEvent::FocusOut) {
      auto *focusEvent = static_cast<QFocusEvent *>(event);
      if (focusEvent->reason() != Qt::PopupFocusReason) {
        commit();
      }
    }
  }

  if (!isEditing()) {
    return QWidget::eventFilter(watched, event);
  }
  if (event->type() == QEvent::ShortcutOverride &&
      static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
    event->accept();
    return true;
  }
  if (event->type() == QEvent::KeyPress &&
      static_cast<QKeyEvent *>(event)->key() == Qt::Key_Escape) {
    cancel();
    return true;
  }
  if (event->type() == QEvent::MouseButtonPress) {
    auto *pressed = qobject_cast<QWidget *>(watched);
    if (pressed && pressed != this && !isAncestorOf(pressed)) {
      commit();
    }
  }
  return QWidget::eventFilter(watched, event);
}

}