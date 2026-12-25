#include "common-qt/resizable_text_edit.h"
#include "common-qt/design_tokens.h"
#include "common-qt/splitter.h"
#include "common-qt/theme.h"

#include <QBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QSizePolicy>

namespace CommonUi {

namespace {

/// The editor never shrinks below this: further up a drag stops reading as a
/// resize and the grip starts fighting the pane's own minimum.
int minEditorHeight() {
  return scalePx(DesignTokens::Card::TextEditorMinHeight);
}

}

ResizeGripHandle::ResizeGripHandle(QWidget *parent) : QWidget(parent) {
  setFixedHeight(scalePx(DesignTokens::Card::SplitterGripExtent));
  setCursor(Qt::SplitVCursor);
  // The grip paints its own dots over whatever is behind it.
  makeFlat(this);
}

void ResizeGripHandle::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  paintSplitterGrip(painter, rect(), Qt::Vertical);
}

void ResizeGripHandle::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    m_dragging = true;
    m_dragStartY = event->globalPosition().toPoint().y();
    if (QPlainTextEdit *editor =
            parentWidget()->findChild<QPlainTextEdit *>(QString(), Qt::FindDirectChildrenOnly)) {
      m_dragStartHeight = editor->height();
    }
    emit dragStarted(m_dragStartHeight);
    event->accept();
    return;
  }
  QWidget::mousePressEvent(event);
}

void ResizeGripHandle::mouseMoveEvent(QMouseEvent *event) {
  if (m_dragging) {
    const int currentY = event->globalPosition().toPoint().y();
    emit heightRequested(m_dragStartHeight + currentY - m_dragStartY);
    event->accept();
    return;
  }
  QWidget::mouseMoveEvent(event);
}

void ResizeGripHandle::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    m_dragging = false;
    event->accept();
    return;
  }
  QWidget::mouseReleaseEvent(event);
}

ResizableTextEdit::ResizableTextEdit(QWidget *parent) : QFrame(parent) {
  initUi(QString(), QString());
}

ResizableTextEdit::ResizableTextEdit(const QString &title, const QString &hint, QWidget *parent)
    : QFrame(parent) {
  initUi(title, hint);
}

void ResizableTextEdit::initUi(const QString &title, const QString &hint) {
  // Fixed vertical policy keeps parent layouts from adding slack around the grip.
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(scalePx(DesignTokens::Spacing::Space2));

  m_titleLabel = new QLabel(this);
  setStyleVariant(m_titleLabel, StyleVariant::Section);
  layout->addWidget(m_titleLabel);

  m_hintLabel = new QLabel(this);
  setStyleVariant(m_hintLabel, StyleVariant::Hint);
  m_hintLabel->setWordWrap(true);
  layout->addWidget(m_hintLabel);

  auto *editorStack = new QWidget(this);
  auto *stackLayout = new QVBoxLayout(editorStack);
  stackLayout->setContentsMargins(0, 0, 0, 0);
  stackLayout->setSpacing(0);

  m_editor = new QPlainTextEdit(editorStack);
  m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
  m_editor->setFixedHeight(scalePx(DesignTokens::Card::TextEditorHeight));
  m_editor->setProperty(StyleProperties::ResizeGripBottom, true);
  connect(m_editor, &QPlainTextEdit::textChanged, this, &ResizableTextEdit::textChanged);
  stackLayout->addWidget(m_editor);

  m_gripHandle = new ResizeGripHandle(editorStack);
  connect(m_gripHandle, &ResizeGripHandle::dragStarted, this, [this](int editorHeight) {
    m_dragStartEditorHeight = editorHeight;
    m_dragStartEditorMinimumHeight = m_editor->minimumHeight();
    m_lastRequestedEditorHeight = editorHeight;
    m_dragStartWindowHeight = window()->height();
    m_dragStartWindowMinimumHeight = window()->minimumHeight();
  });
  connect(m_gripHandle, &ResizeGripHandle::heightRequested, this, [this](int height) {
    const int newH = qMax(minEditorHeight(), height);
    if (m_editorExpands) {
      if (m_resizeWindowWithEditor) {
        m_editor->setFixedHeight(newH);
      } else {
        // An expanding editor's actual height may exceed its minimum because
        // the parent layout stretched it. Keep the configured minimum plus the
        // drag delta so a round trip restores the floor instead of pinning the
        // editor to its stretched height.
        const int minimum = m_dragStartEditorMinimumHeight +
                            (newH - m_dragStartEditorHeight);
        m_editor->setMinimumHeight(qMax(minEditorHeight(), minimum));
      }
    } else {
      m_editor->setFixedHeight(newH);
    }
    const int delta = newH - m_lastRequestedEditorHeight;
    m_lastRequestedEditorHeight = newH;
    emit editorResizeDeltaRequested(delta);
    if (m_resizeWindowWithEditor && m_editorExpands) {
      QWidget *host = window();
      if (!host->isMaximized() && !host->isFullScreen()) {
        const int editorDelta = newH - m_dragStartEditorHeight;
        const int minimumHeight = m_dragStartWindowMinimumHeight + editorDelta;
        host->setMinimumHeight(qMax(0, minimumHeight));
        const int windowHeight = m_dragStartWindowHeight + editorDelta;
        host->resize(host->width(), windowHeight);
      }
    }
  });
  stackLayout->addWidget(m_gripHandle);
  layout->addWidget(editorStack);
  layout->addStretch(1);

  setTitle(title);
  setHint(hint);
}

void ResizableTextEdit::setTitle(const QString &title) {
  m_titleLabel->setText(title);
  m_titleLabel->setVisible(!title.isEmpty());
}

void ResizableTextEdit::setHint(const QString &hint) {
  m_hintLabel->setText(hint);
  m_hintLabel->setVisible(!hint.isEmpty());
}

void ResizableTextEdit::setPlaceholderText(const QString &placeholder) {
  m_editor->setPlaceholderText(placeholder);
}

QStringList ResizableTextEdit::items() const {
  QStringList result;
  const QStringList lines = m_editor->toPlainText().split('\n', Qt::SkipEmptyParts);
  for (const QString &line : lines) {
    const QString tr = line.trimmed();
    if (!tr.isEmpty()) {
      result.append(tr);
    }
  }
  return result;
}

void ResizableTextEdit::setItems(const QStringList &items) {
  m_editor->setPlainText(items.join(QLatin1Char('\n')));
}

QString ResizableTextEdit::text() const {
  return m_editor->toPlainText();
}

void ResizableTextEdit::setText(const QString &text) {
  m_editor->setPlainText(text);
}

int ResizableTextEdit::editorHeight() const {
  return m_editor->height();
}

void ResizableTextEdit::setEditorHeight(int height) {
  const int clamped = qMax(minEditorHeight(), height);
  if (m_editorExpands) {
    m_editor->setMinimumHeight(clamped);
  } else {
    m_editor->setFixedHeight(clamped);
  }
}

void ResizableTextEdit::setEditorExpands(bool expands) {
  if (m_editorExpands == expands) {
    return;
  }
  m_editorExpands = expands;

  auto *box = qobject_cast<QBoxLayout *>(layout());
  auto *stack = qobject_cast<QBoxLayout *>(m_editor->parentWidget()->layout());
  if (expands) {
    const int minimumHeight = qMax(minEditorHeight(), m_editor->minimumHeight());
    m_editor->setMinimumHeight(minimumHeight);
    m_editor->setMaximumHeight(QWIDGETSIZE_MAX);
    m_editor->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    if (stack) {
      stack->setStretchFactor(m_editor, 1);
    }
    if (box) {
      box->setStretchFactor(m_editor->parentWidget(), 1);
      // The trailing spacer would otherwise take half of the extra height.
      box->setStretch(box->count() - 1, 0);
    }
  } else {
    const int height = qMax(minEditorHeight(), m_editor->height());
    m_editor->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_editor->setFixedHeight(height);
    if (stack) {
      stack->setStretchFactor(m_editor, 0);
    }
    if (box) {
      box->setStretchFactor(m_editor->parentWidget(), 0);
      box->setStretch(box->count() - 1, 1);
    }
  }
  updateGeometry();
}

void ResizableTextEdit::setResizeWindowWithEditor(bool enabled) {
  m_resizeWindowWithEditor = enabled;
}

void ResizableTextEdit::setResizeGripVisible(bool visible) {
  m_gripHandle->setVisible(visible);
}

}
