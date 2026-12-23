#include "common-qt/focus_navigator.h"

#include "common-qt/inline_completer.h"
#include <common-qt/widgets.h>
#include <QModelIndex>

namespace CommonUi {

FocusNavigator::FocusNavigator(QLineEdit *search, QAbstractItemView *view,
                               QObject *parent)
    : QObject(parent), m_search(search), m_view(view),
      m_lastFocusSource(search) {
  addFocusSource(search);
  if (m_view) {
    m_view->installEventFilter(this);
    if (m_view->viewport()) {
      m_view->viewport()->installEventFilter(this);
    }
  }
}

void FocusNavigator::setOptions(const Options &options) {
  m_options = options;
}

void FocusNavigator::addFocusSource(QWidget *source) {
  if (!source || focusSource(source)) {
    return;
  }
  m_focusSources.append(source);
  source->installEventFilter(this);
}

QWidget *FocusNavigator::lastFocusSource() const {
  return m_lastFocusSource;
}

bool FocusNavigator::isViewObject(QObject *object) const {
  return m_view &&
         (object == m_view || object == m_view->viewport());
}

QWidget *FocusNavigator::focusSource(QObject *object) const {
  for (const auto &source : m_focusSources) {
    if (source && source == object) {
      return source;
    }
  }
  return nullptr;
}

void FocusNavigator::focusList(QWidget *source) {
  if (!m_view) {
    return;
  }
  m_lastFocusSource = source;
  if (m_options.selectFirstRowWhenFocusing && m_view->model() &&
      m_view->model()->rowCount() > 0) {
    m_view->setCurrentIndex(m_view->model()->index(0, 0));
  }
  m_view->setFocus();
}

bool FocusNavigator::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() != QEvent::KeyPress) {
    return QObject::eventFilter(watched, event);
  }

  auto *keyEvent = static_cast<QKeyEvent *>(event);
  if (QWidget *source = focusSource(watched)) {
    if (m_options.searchTabToList && source == m_search &&
        (keyEvent->key() == Qt::Key_Tab ||
         keyEvent->key() == Qt::Key_Backtab)) {
      if (keyEvent->key() == Qt::Key_Tab && keyEvent->modifiers() == Qt::NoModifier &&
          InlineCompleter::hasActiveSuggestion(source)) {
        return false;
      }
      focusList(source);
      return true;
    }
    if (m_options.searchDownToList && keyEvent->key() == Qt::Key_Down) {
      focusList(source);
      return true;
    }
  }

  if (!isViewObject(watched)) {
    return QObject::eventFilter(watched, event);
  }

  if (m_options.listTabToSearch &&
      (keyEvent->key() == Qt::Key_Tab ||
       keyEvent->key() == Qt::Key_Backtab) && m_search) {
    m_search->setFocus();
    return true;
  }

  if (m_options.listUpToSearch && keyEvent->key() == Qt::Key_Up && m_view &&
      m_view->currentIndex().row() == 0) {
    QWidget *target = m_lastFocusSource ? m_lastFocusSource.data()
                                        : m_search.data();
    if (target) {
      target->setFocus();
      return true;
    }
  }

  const QString text = keyEvent->text();
  const auto modifiers = keyEvent->modifiers();
  if (m_options.typeToSearch && m_search && !text.isEmpty() &&
      !(modifiers & (Qt::ControlModifier | Qt::AltModifier |
                     Qt::MetaModifier))) {
    m_search->setFocus();
    m_search->setText(m_search->text() + text);
    return true;
  }

  return QObject::eventFilter(watched, event);
}

}