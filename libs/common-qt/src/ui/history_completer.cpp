#include "common-qt/history_completer.h"

#include <QAbstractItemView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QStringListModel>

namespace CommonUi {

HistoryCompleter::HistoryCompleter(QObject *parent)
    : QCompleter(parent), m_model(new QStringListModel(this)) {
  setModel(m_model);
  setModelSorting(QCompleter::UnsortedModel);
  setCompletionMode(QCompleter::PopupCompletion);
  setCaseSensitivity(Qt::CaseInsensitive);
  // A stored value is a whole phrase, so any substring the user remembers is
  // enough to find it again (match-starts would hide "content:report" until
  // the user retyped "content:").
  setFilterMode(Qt::MatchContains);
  setWrapAround(false);
  setMaxVisibleItems(12);
}

HistoryCompleter::~HistoryCompleter() = default;

void HistoryCompleter::setEntries(const QStringList &entries) {
  QStringList normalized;
  normalized.reserve(entries.size());
  for (const QString &entry : entries) {
    const QString trimmed = entry.trimmed();
    if (!trimmed.isEmpty() && !normalized.contains(trimmed)) {
      normalized.append(trimmed);
    }
  }
  m_model->setStringList(normalized);
}

QStringList HistoryCompleter::entries() const {
  return m_model->stringList();
}

void HistoryCompleter::attachTo(QLineEdit *edit) {
  if (!edit || m_edit == edit) {
    return;
  }
  if (m_edit) {
    m_edit->removeEventFilter(this);
    disconnect(m_edit, nullptr, this, nullptr);
  }

  m_edit = edit;
  // Deliberately not QLineEdit::setCompleter(): Qt opens an attached
  // completer's popup as soon as the user types, which covers the results.
  // The completer positions its popup against this widget and this class
  // forwards the few keys the popup needs.
  setWidget(edit);
  edit->installEventFilter(this);

  // The popup is opt-in (Ctrl+Space): typing does not open it, but it keeps
  // following the text once the user has opened it.
  connect(edit, &QLineEdit::textEdited, this, [this](const QString &text) {
    if (!popup() || !popup()->isVisible()) {
      return;
    }
    if (text.trimmed().isEmpty()) {
      popup()->hide();
      return;
    }
    setCompletionPrefix(text);
    if (completionCount() > 0) {
      complete();
    } else {
      popup()->hide();
    }
  });

  // The popup replaces the text with the chosen entry instead of appending
  // the unmatched tail to what the user typed.
  connect(this, QOverload<const QString &>::of(&QCompleter::activated), this,
          [this](const QString &completion) {
            if (!m_edit) {
              return;
            }
            m_edit->setText(completion);
            m_edit->setCursorPosition(completion.size());
            m_edit->setFocus();
          });
}

void HistoryCompleter::showCompletions() {
  if (!m_edit) {
    return;
  }

  setCompletionPrefix(m_edit->text().trimmed());
  if (completionCount() == 0) {
    // The shortcut browses the history even when the current text matches
    // nothing, rather than popping up an empty list.
    setCompletionPrefix(QString());
  }
  if (completionCount() == 0) {
    return;
  }
  complete();
}

void HistoryCompleter::toggleCompletions() {
  if (completionsVisible()) {
    popup()->hide();
    return;
  }
  showCompletions();
}

bool HistoryCompleter::completionsVisible() const {
  return popup() && popup()->isVisible();
}

bool HistoryCompleter::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_edit && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->key() == Qt::Key_Space &&
        (keyEvent->modifiers() & Qt::ControlModifier)) {
      toggleCompletions();
      return true;
    }
    if (completionsVisible()) {
      switch (keyEvent->key()) {
      case Qt::Key_Escape:
        popup()->hide();
        return true;
      case Qt::Key_Down:
        moveCurrentCompletion(1);
        return true;
      case Qt::Key_Up:
        moveCurrentCompletion(-1);
        return true;
      case Qt::Key_Return:
      case Qt::Key_Enter:
      case Qt::Key_Tab:
        acceptCurrentCompletion();
        return true;
      default:
        break;
      }
    }
  }
  return QCompleter::eventFilter(watched, event);
}

void HistoryCompleter::moveCurrentCompletion(int delta) {
  const int count = completionCount();
  if (!popup() || count == 0) {
    return;
  }
  int row = popup()->currentIndex().row();
  if (row < 0 || row >= count) {
    row = delta > 0 ? 0 : count - 1;
  } else {
    row = (row + delta + count) % count;
  }
  setCurrentRow(row);
}

void HistoryCompleter::acceptCurrentCompletion() {
  if (!popup() || !m_edit) {
    return;
  }
  int row = popup()->currentIndex().row();
  if (row < 0 || row >= completionCount()) {
    row = 0;
  }
  if (!setCurrentRow(row)) {
    return;
  }
  const QString completion = currentCompletion();
  popup()->hide();
  m_edit->setText(completion);
  m_edit->setCursorPosition(completion.size());
  m_edit->setFocus();
}

}