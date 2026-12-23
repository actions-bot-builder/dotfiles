#include "common-qt/form_field.h"

#include "common-qt/theme.h"

#include <QLabel>
#include <QVBoxLayout>

namespace CommonUi {

FormField::FormField(QWidget *parent) : QWidget(parent) { initUi(); }

FormField::FormField(const QString &label, QWidget *content, QWidget *parent)
    : QWidget(parent) {
  initUi();
  setLabelText(label);
  if (content) {
    setContent(content);
  }
}

void FormField::initUi() {
  // Scoped to the class so the transparent background does not cascade onto
  // the content input, which must keep the application stylesheet's fill.
  m_layout = new QVBoxLayout(this);
  m_layout->setContentsMargins(0, 0, 0, 0);
  m_layout->setSpacing(3);

  m_label = new QLabel(this);
  setStyleVariant(m_label, StyleVariant::Section);
  m_label->setVisible(false);
  m_layout->addWidget(m_label);

  m_hint = new QLabel(this);
  setStyleVariant(m_hint, StyleVariant::Hint);
  m_hint->setWordWrap(true);
  m_hint->setVisible(false);
  m_layout->addWidget(m_hint);
}

void FormField::setLabelText(const QString &text) {
  m_label->setText(text);
  m_label->setVisible(!text.isEmpty());
}

QString FormField::labelText() const { return m_label->text(); }

void FormField::setHintText(const QString &text) {
  m_hint->setText(text);
  m_hint->setVisible(!text.isEmpty());
}

QString FormField::hintText() const { return m_hint->text(); }

void FormField::setContent(QWidget *content) {
  if (m_content == content) {
    return;
  }
  if (m_content) {
    m_layout->removeWidget(m_content);
    m_content->deleteLater();
  }
  m_content = content;
  if (m_content) {
    m_content->setParent(this);
    m_layout->addWidget(m_content);
  }
}

}