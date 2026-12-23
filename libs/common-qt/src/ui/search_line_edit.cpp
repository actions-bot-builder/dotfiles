#include "common-qt/search_line_edit.h"
#include "common-qt/debouncer.h"

#include <QEvent>
#include <QKeyEvent>

namespace CommonUi {

SearchLineEdit::SearchLineEdit(QWidget *parent) : QLineEdit(parent) {}

SearchLineEdit::SearchLineEdit(const QString &placeholderText, QWidget *parent)
    : QLineEdit(parent) {
  setPlaceholderText(placeholderText);
}

void SearchLineEdit::setDebounceInterval(int msec) {
  m_debounceIntervalMsec = msec > 0 ? msec : 0;
  if (m_debounceIntervalMsec == 0) {
    if (m_debounceTimer) {
      m_debounceTimer->cancel();
    }
    return;
  }
  if (!m_debounceTimer) {
        m_debounceTimer = new Debouncer(m_debounceIntervalMsec, this);
    connect(this, &QLineEdit::textChanged, this,
            &SearchLineEdit::queueFilter);
  }
      m_debounceTimer->setInterval(m_debounceIntervalMsec);
}

void SearchLineEdit::queueFilter() {
  if (m_debounceTimer && m_debounceIntervalMsec > 0) {
    m_debounceTimer->call([this]() { emit filterQueued(); });
  }
}

bool SearchLineEdit::flushFilter() {
  return m_debounceTimer && m_debounceTimer->cancel();
}

bool SearchLineEdit::event(QEvent *event) {
  if (event->type() == QEvent::ShortcutOverride) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->key() == Qt::Key_Escape && !text().isEmpty()) {
      event->accept();
      return true;
    }
  }
  return QLineEdit::event(event);
}

void SearchLineEdit::keyPressEvent(QKeyEvent *event) {
  if (event->key() == Qt::Key_Escape) {
    if (!text().isEmpty()) {
      clear();
      event->accept();
      emit cleared();
      return;
    }
    emit escapePressed();
    event->accept();
    return;
  }

  if (event->key() == Qt::Key_Down) {
    emit downArrowPressed();
    event->accept();
    return;
  }

  if (event->key() == Qt::Key_Up) {
    emit upArrowPressed();
    event->accept();
    return;
  }

  QLineEdit::keyPressEvent(event);
}

}