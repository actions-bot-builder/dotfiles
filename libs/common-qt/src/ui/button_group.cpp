#include "common-qt/button_group.h"

#include "common-qt/small_button.h"
#include "common-qt/theme.h"

#include <QButtonGroup>
#include <common-qt/widgets.h>
#include <QLayout>

namespace CommonUi {

namespace {

QColor defaultToggleColor() {
  return themeColor(ColorRole::Selection);
}

/// Segments share an edge with no gap; the style paints the common surface.
class SegmentLayout final : public QLayout {
public:
  explicit SegmentLayout(QWidget *parent) : QLayout(parent) {}
  ~SegmentLayout() override {
    while (QLayoutItem *item = takeAt(0)) {
      delete item;
    }
  }

  void addItem(QLayoutItem *item) override { m_items.append(item); }
  int count() const override { return m_items.size(); }
  QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
  QLayoutItem *takeAt(int index) override {
    if (index < 0 || index >= m_items.size()) {
      return nullptr;
    }
    return m_items.takeAt(index);
  }
  Qt::Orientations expandingDirections() const override { return {}; }
  bool hasHeightForWidth() const override { return false; }

  QSize sizeHint() const override {
    int width = 0;
    int height = 0;
    for (const QLayoutItem *item : m_items) {
      const QSize itemHint = item->sizeHint();
      width += itemHint.width();
      height = qMax(height, itemHint.height());
    }
    return QSize(width, height);
  }

  QSize minimumSize() const override {
    int width = 0;
    int height = 0;
    for (const QLayoutItem *item : m_items) {
      const QSize itemMinimum = item->minimumSize();
      width += itemMinimum.width();
      height = qMax(height, itemMinimum.height());
    }
    return QSize(width, height);
  }

  void setGeometry(const QRect &rect) override {
    QLayout::setGeometry(rect);
    int x = rect.x();
    for (QLayoutItem *item : m_items) {
      const QSize itemHint = item->sizeHint();
      const int height = qMin(rect.height(), itemHint.height());
      item->setGeometry(
          QRect(x, rect.y() + (rect.height() - height) / 2, itemHint.width(), height));
      x += itemHint.width();
    }
  }

private:
  QList<QLayoutItem *> m_items;
};

}
ButtonGroup::ButtonGroup(ButtonSize size, QWidget *parent) : QWidget(parent), m_size(size) {
  auto *layout = new SegmentLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  m_group = new QButtonGroup(this);
  m_group->setExclusive(true);
  connect(m_group, &QButtonGroup::idClicked, this, &ButtonGroup::buttonClicked);
  connect(m_group, &QButtonGroup::idToggled, this, [this](int, bool) { restoreSegmentOrder(); });
}

QPushButton *ButtonGroup::addButton(const QString &text, int id, bool checkable) {
  QPushButton *button = m_size == ButtonSize::S
                            ? static_cast<QPushButton *>(new SmallButton(text, this))
                            : new QPushButton(text, this);
  return addButton(button, id, checkable);
}

QPushButton *ButtonGroup::addButton(QPushButton *button, int id, bool checkable) {
  if (!button) {
    return nullptr;
  }
  if (id < 0) {
    id = 0;
    while (m_group->button(id)) {
      ++id;
    }
  }

  QPushButton *btn = button;
  btn->setCursor(Qt::PointingHandCursor);
  btn->setCheckable(checkable);
  btn->installEventFilter(this);
  m_group->addButton(btn, id);
  m_buttons.append(btn);
  m_toggleColors.insert(btn, defaultToggleColor());

  layout()->addWidget(btn);
  applySegmentStyles();
  return btn;
}

QPushButton *ButtonGroup::button(int id) const {
  return qobject_cast<QPushButton *>(m_group->button(id));
}

QList<QPushButton *> ButtonGroup::buttons() const {
  return m_buttons;
}

int ButtonGroup::checkedId() const {
  return m_group->checkedId();
}

void ButtonGroup::setToggleColor(QPushButton *button, const QColor &color) {
  if (!button || !m_buttons.contains(button)) {
    return;
  }
  m_toggleColors.insert(button, color.isValid() ? color : defaultToggleColor());
  applySegmentStyles();
}

void ButtonGroup::setToggleColor(int id, const QColor &color) {
  setToggleColor(button(id), color);
}

QColor ButtonGroup::toggleColor(QPushButton *button) const {
  return m_toggleColors.value(button, defaultToggleColor());
}

QColor ButtonGroup::toggleColor(int id) const {
  return toggleColor(button(id));
}

void ButtonGroup::setCheckedId(int id) {
  const bool exclusive = m_group->exclusive();
  m_group->setExclusive(false);
  for (auto *btn : m_buttons) {
    btn->setChecked(m_group->id(btn) == id);
  }
  m_group->setExclusive(exclusive);
}

void ButtonGroup::setExclusive(bool exclusive) {
  m_group->setExclusive(exclusive);
}

bool ButtonGroup::isExclusive() const {
  return m_group->exclusive();
}

void ButtonGroup::setPinnedButton(QPushButton *button) {
  m_pinned = (button && m_buttons.contains(button)) ? button : nullptr;
  restoreSegmentOrder();
}

void ButtonGroup::applySegmentStyles() {
  for (int i = 0; i < m_buttons.size(); ++i) {
    auto *btn = m_buttons[i];
    const SegmentPosition position = m_buttons.size() == 1
        ? SegmentPosition::Only
        : (i == 0 ? SegmentPosition::First
                  : (i == m_buttons.size() - 1 ? SegmentPosition::Last
                                               : SegmentPosition::Middle));
    setSegmentPosition(btn, position);
    btn->setProperty(StyleProperties::SegmentToggleColor, toggleColor(btn));
    if (QStyle *style = btn->style()) {
      style->unpolish(btn);
      style->polish(btn);
    }
    btn->update();
  }
}

bool ButtonGroup::eventFilter(QObject *watched, QEvent *event) {
  auto *button = qobject_cast<QPushButton *>(watched);
  if (!button || !m_buttons.contains(button)) {
    return QWidget::eventFilter(watched, event);
  }

  if (event->type() == QEvent::Enter) {
    if (m_pinned && m_pinned != button) {
      m_pinned->raise();
    }
    // Keep the hovered segment above a pinned control when adjacent fills meet.
    button->raise();
  } else if (event->type() == QEvent::Leave) {
    restoreSegmentOrder();
  }
  return QWidget::eventFilter(watched, event);
}

void ButtonGroup::restoreSegmentOrder() {
  for (auto *button : m_buttons) {
    button->raise();
  }
  for (auto *button : m_buttons) {
    if (button->isChecked()) {
      button->raise();
      break;
    }
  }
  if (m_pinned) {
    m_pinned->raise();
  }
}

}
