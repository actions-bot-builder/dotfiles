#include "common-qt/empty_state.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>

namespace CommonUi {

EmptyState::EmptyState(QWidget *parent) : QWidget(parent) {
  m_layout = new QVBoxLayout(this);
  m_layout->setContentsMargins(12, 12, 12, 12);
  m_layout->setSpacing(8);

  m_icon = new QLabel(this);
  m_icon->setAlignment(Qt::AlignCenter);
  m_icon->hide();

  m_title = new QLabel(this);
  m_title->setAlignment(Qt::AlignCenter);
  m_title->setWordWrap(true);
  setStyleVariant(m_title, StyleVariant::Empty);

  m_message = new QLabel(this);
  m_message->setAlignment(Qt::AlignCenter);
  m_message->setWordWrap(true);
  setStyleVariant(m_message, StyleVariant::Muted);

  m_action = new QPushButton(this);
  m_action->setCursor(Qt::PointingHandCursor);
  m_action->hide();
  connect(m_action, &QPushButton::clicked, this, [this]() {
    emit actionTriggered();
    if (m_actionHandler) {
      m_actionHandler();
    }
  });

  m_layout->addStretch(1);
  m_layout->addWidget(m_icon, 0, Qt::AlignHCenter);
  m_layout->addWidget(m_title);
  m_layout->addWidget(m_message);
  m_layout->addWidget(m_action, 0, Qt::AlignHCenter);
  m_layout->addStretch(1);

  updateContentVisibility();
}

void EmptyState::setTitle(const QString &title) {
  m_title->setText(title);
  updateContentVisibility();
}

void EmptyState::setMessage(const QString &message) {
  m_message->setText(message);
  updateContentVisibility();
}

void EmptyState::setIcon(const QIcon &icon) {
  m_icon->setPixmap(icon.pixmap(48, 48));
  m_icon->setVisible(!icon.isNull());
}

void EmptyState::clearIcon() {
  m_icon->clear();
  m_icon->hide();
}

void EmptyState::setAction(const QString &text, std::function<void()> handler) {
  m_actionHandler = std::move(handler);
  m_action->setText(text);
  m_action->setVisible(!text.trimmed().isEmpty());
}

void EmptyState::clearAction() {
  m_actionHandler = nullptr;
  m_action->setText(QString());
  m_action->hide();
}

void EmptyState::setTextAlignment(Qt::Alignment alignment) {
  m_title->setAlignment(alignment);
  m_message->setAlignment(alignment);
}

void EmptyState::setContentCentered(bool centered) {
  QLayoutItem *first = m_layout->itemAt(0);
  QLayoutItem *last = m_layout->itemAt(m_layout->count() - 1);
  const bool hasStretches = first && first->spacerItem() && last && last->spacerItem();
  if (centered == hasStretches) {
    return;
  }
  if (centered) {
    m_layout->insertStretch(0, 1);
    m_layout->addStretch(1);
  } else {
    delete m_layout->takeAt(m_layout->count() - 1);
    delete m_layout->takeAt(0);
  }
}

void EmptyState::updateContentVisibility() {
  m_title->setVisible(!m_title->text().isEmpty());
  m_message->setVisible(!m_message->text().isEmpty());
}

}