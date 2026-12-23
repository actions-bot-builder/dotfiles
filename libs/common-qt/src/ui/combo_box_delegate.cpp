#include "common-qt/combo_box_delegate.h"

#include <common-qt/widgets.h>

#include <QMouseEvent>
#include <QPointer>
#include <utility>

namespace CommonUi {

namespace {

class ComboHoverFilter final : public QObject {
public:
  explicit ComboHoverFilter(QComboBox *combo) : QObject(combo), m_combo(combo) {}

protected:
  bool eventFilter(QObject *obj, QEvent *event) override {
    if (m_combo && m_combo->view()) {
      if (event->type() == QEvent::MouseMove) {
        auto *me = static_cast<QMouseEvent *>(event);
        const QModelIndex index = m_combo->view()->indexAt(me->pos());
        if (index.isValid() && index != m_combo->view()->currentIndex()) {
          m_combo->view()->setCurrentIndex(index);
        }
      }
    }
    return QObject::eventFilter(obj, event);
  }

private:
  QPointer<QComboBox> m_combo;
};

/// Selects `text` case-insensitively, adding it when the list does not contain
/// it so a legacy value survives an edit.
void selectOrAppend(QComboBox *combo, const QString &text) {
  const QString current = text.trimmed();
  for (int index = 0; index < combo->count(); ++index) {
    if (combo->itemText(index).compare(current, Qt::CaseInsensitive) == 0) {
      combo->setCurrentIndex(index);
      return;
    }
  }
  if (!current.isEmpty()) {
    combo->addItem(current);
    combo->setCurrentIndex(combo->count() - 1);
  }
}

}
ComboBoxDelegate::ComboBoxDelegate(QStringList options, QObject *parent)
    : QStyledItemDelegate(parent), m_options(std::move(options)) {}

ComboBoxDelegate::ComboBoxDelegate(OptionsProvider optionsProvider, QObject *parent)
    : QStyledItemDelegate(parent), m_optionsProvider(std::move(optionsProvider)) {}

void ComboBoxDelegate::setMinimumEditorWidth(int width) {
  m_minimumWidth = qMax(0, width);
}

void ComboBoxDelegate::setValueRole(int role) {
  m_valueRole = role;
}

void ComboBoxDelegate::setSelectionHandler(SelectionHandler handler) {
  m_selectionHandler = std::move(handler);
}

void ComboBoxDelegate::setEditorDecorator(EditorDecorator decorator) {
  m_editorDecorator = std::move(decorator);
}

QStringList ComboBoxDelegate::optionsFor(const QModelIndex &index) const {
  return m_optionsProvider ? m_optionsProvider(index) : m_options;
}

QWidget *ComboBoxDelegate::createEditor(QWidget *parent, const QStyleOptionViewItem &,
                                        const QModelIndex &index) const {
  const QStringList options = optionsFor(index);
  if (m_selectionHandler && options.isEmpty()) {
    // Nothing this cell can change: a menu with no entries is not a menu.
    return nullptr;
  }
  auto *combo = new QComboBox(parent);
  combo->setFocusPolicy(Qt::StrongFocus);
  combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  combo->addItems(options);
  if (m_editorDecorator) {
    m_editorDecorator(combo);
  }
  if (combo->view()) {
    combo->view()->setTextElideMode(Qt::ElideNone);
    combo->view()->setMinimumWidth(m_minimumWidth);
    combo->view()->setMouseTracking(true);
    if (combo->view()->viewport()) {
      combo->view()->viewport()->setAttribute(Qt::WA_Hover, true);
      combo->view()->viewport()->setMouseTracking(true);
      combo->view()->viewport()->installEventFilter(new ComboHoverFilter(combo));
    }
  }
  combo->setToolTip(index.data(Qt::ToolTipRole).toString());
  auto *self = const_cast<ComboBoxDelegate *>(this);
  if (m_selectionHandler) {
    // Action menu: nothing in the list is the cell's current value, so the
    // status stays readable as the closed editor's placeholder.
    combo->setCurrentIndex(-1);
    combo->setPlaceholderText(index.data(m_valueRole).toString());
    connect(combo, QOverload<int>::of(&QComboBox::activated), self,
            [self, combo, index](int chosen) {
              if (chosen < 0) {
                return;
              }
              const QString choice = combo->itemText(chosen);
              emit self->closeEditor(combo, QAbstractItemDelegate::NoHint);
              if (self->m_selectionHandler) {
                self->m_selectionHandler(index, choice);
              }
            });
    return combo;
  }
  selectOrAppend(combo, index.data(m_valueRole).toString());
  connect(combo, QOverload<int>::of(&QComboBox::activated), self, [self, combo]() {
    emit self->commitData(combo);
    emit self->closeEditor(combo);
  });
  return combo;
}

void ComboBoxDelegate::setEditorData(QWidget *editor, const QModelIndex &index) const {
  auto *combo = qobject_cast<QComboBox *>(editor);
  if (!combo || m_selectionHandler) {
    return;
  }
  selectOrAppend(combo, index.data(m_valueRole).toString());
}

void ComboBoxDelegate::setModelData(QWidget *editor, QAbstractItemModel *model,
                                    const QModelIndex &index) const {
  if (m_selectionHandler) {
    // Action menus do not edit the cell value. In particular, closing an
    // unselected menu must not commit the combo's empty currentText() over the
    // value displayed by the item.
    return;
  }
  auto *combo = qobject_cast<QComboBox *>(editor);
  if (!combo) {
    return;
  }
  model->setData(index, combo->currentText(), m_valueRole);
}

void ComboBoxDelegate::updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                                            const QModelIndex &) const {
  const int width = qMax(option.rect.width(), m_minimumWidth);
  int left = option.rect.left();
  if (QWidget *parent = editor->parentWidget()) {
    const int maxRight = parent->width() - 4;
    if (left + width > maxRight) {
      left = qMax(4, maxRight - width);
    }
  }
  editor->setGeometry(QRect(left, option.rect.top() - 1, width, option.rect.height() + 2));
  editor->raise();
}

}
