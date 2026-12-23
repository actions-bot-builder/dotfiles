#include <common-qt/filter_pill_bar.h>

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QButtonGroup>


namespace CommonUi {

FilterPillBar::FilterPillBar(QWidget *parent) : QWidget(parent) {
  m_layout = new QHBoxLayout(this);
  m_layout->setContentsMargins(0, 0, 0, 0);
  m_layout->setSpacing(6);
  m_layout->addStretch(1);

  m_group = new QButtonGroup(this);
  m_group->setExclusive(true);
  connect(m_group, &QButtonGroup::idClicked, this, &FilterPillBar::selectionChanged);
}

QPushButton *FilterPillBar::addPill(int id, const QString &label, const QIcon &icon,
                                    const QString &tooltip) {
  if (id < 0 || m_buttons.contains(id)) {
    id = m_nextId;
    while (m_buttons.contains(id)) {
      ++id;
    }
  }
  m_nextId = std::max(m_nextId, id + 1);

  auto *button = new QPushButton(label, this);
  button->setCheckable(true);
  button->setCursor(Qt::PointingHandCursor);
  button->setToolTip(tooltip);
  if (!icon.isNull()) {
    button->setIcon(icon);
    button->setIconSize(QSize(15, 15));
  }
  setStyleVariant(button, StyleVariant::Pill);

  m_buttons.insert(id, button);
  m_labels.insert(id, label);
  m_order.append(id);
  m_group->addButton(button, id);
  // The trailing stretch stays last so addTrailingWidget() can insert before
  // it and the pills never spread across the row.
  m_layout->insertWidget(m_layout->count() - 1, button);
  return button;
}

QPushButton *FilterPillBar::pill(int id) const {
  return m_buttons.value(id, nullptr);
}

QList<QPushButton *> FilterPillBar::pills() const {
  QList<QPushButton *> buttons;
  buttons.reserve(m_order.size());
  for (int id : m_order) {
    buttons.append(m_buttons.value(id));
  }
  return buttons;
}

int FilterPillBar::checkedId() const {
  const int id = m_group->checkedId();
  return id;
}

void FilterPillBar::setCheckedId(int id) {
  if (id < 0) {
    if (QAbstractButton *checked = m_group->checkedButton()) {
      m_group->setExclusive(false);
      checked->setChecked(false);
      m_group->setExclusive(true);
    }
    return;
  }
  if (QPushButton *button = m_buttons.value(id, nullptr)) {
    button->setChecked(true);
  }
}

void FilterPillBar::setPillBadge(int id, int count) {
  if (!m_buttons.contains(id)) {
    return;
  }
  if (count < 0) {
    m_badges.remove(id);
  } else {
    m_badges.insert(id, count);
  }
  applyText(id);
}

int FilterPillBar::pillBadge(int id) const {
  return m_badges.value(id, -1);
}

void FilterPillBar::setPillVisible(int id, bool visible) {
  if (QPushButton *button = m_buttons.value(id, nullptr)) {
    button->setVisible(visible);
  }
}

void FilterPillBar::addTrailingWidget(QWidget *widget, int stretch) {
  if (!widget) {
    return;
  }
  m_layout->addWidget(widget, stretch);
}

void FilterPillBar::setSpacing(int spacing) {
  m_layout->setSpacing(spacing);
}

int FilterPillBar::spacing() const {
  return m_layout->spacing();
}

void FilterPillBar::setExclusive(bool exclusive) {
  m_group->setExclusive(exclusive);
}

bool FilterPillBar::isExclusive() const {
  return m_group->exclusive();
}

void FilterPillBar::applyText(int id) {
  QPushButton *button = m_buttons.value(id, nullptr);
  if (!button) {
    return;
  }
  const QString label = m_labels.value(id);
  const auto badge = m_badges.constFind(id);
  button->setText(badge == m_badges.constEnd() ? label
                                               : QStringLiteral("%1 (%2)").arg(label).arg(*badge));
}

}