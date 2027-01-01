#include "common-qt/tag_chip_editor.h"

#include "common-qt/icons.h"
#include "common-qt/tag_popup.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLayout>
#include <QScreen>
#include <QShortcut>
#include <QSizePolicy>

namespace CommonUi {

/// Left-to-right layout that moves chips onto a new row when the current one
/// is full, bounded by an optional maximum row width.
class ChipFlowLayout final : public QLayout {
public:
  explicit ChipFlowLayout(QWidget *parent) : QLayout(parent) {}
  ~ChipFlowLayout() override {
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
  bool hasHeightForWidth() const override { return true; }

  int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), true); }

  void setGeometry(const QRect &rect) override {
    QLayout::setGeometry(rect);
    arrange(rect, false);
  }

  QSize sizeHint() const override {
    int width = 0;
    int height = 0;
    for (const QLayoutItem *item : m_items) {
      const QSize size = item->sizeHint();
      width += size.width() + spacing();
      height = qMax(height, size.height());
    }
    if (width > 0) {
      width -= spacing();
    }
    return QSize(width, height);
  }

  QSize minimumSize() const override {
    int width = 0;
    int height = 0;
    for (const QLayoutItem *item : m_items) {
      const QSize size = item->sizeHint();
      width = qMax(width, size.width());
      height = qMax(height, size.height());
    }
    return QSize(width, height);
  }

  void setMaxRowWidth(int width) {
    if (m_maxRowWidth == width) {
      return;
    }
    m_maxRowWidth = width;
    invalidate();
  }
  int maxRowWidth() const { return m_maxRowWidth; }

private:
  int arrange(const QRect &rect, bool testOnly) const {
    const int usable = m_maxRowWidth > 0 ? qMin(rect.width(), m_maxRowWidth) : rect.width();
    const int right = rect.x() + qMax(usable, 0);
    int x = rect.x();
    int y = rect.y();
    int rowHeight = 0;

    for (QLayoutItem *item : m_items) {
      const QSize size = item->sizeHint();
      if (x > rect.x() && x + size.width() > right) {
        x = rect.x();
        y += rowHeight + spacing();
        rowHeight = 0;
      }
      if (!testOnly) {
        item->setGeometry(QRect(QPoint(x, y), size));
      }
      x += size.width() + spacing();
      rowHeight = qMax(rowHeight, size.height());
    }

    return y + rowHeight - rect.y();
  }

  QList<QLayoutItem *> m_items;
  int m_maxRowWidth = 0;
};

namespace {

QString cleanTag(const QString &tag) {
  QString cleaned = tag.trimmed();
  while (cleaned.startsWith('#')) {
    cleaned.remove(0, 1);
  }
  return cleaned.trimmed();
}

bool containsTag(const QStringList &tags, const QString &tag) {
  for (const QString &existing : tags) {
    if (existing.compare(tag, Qt::CaseInsensitive) == 0) {
      return true;
    }
  }
  return false;
}

QStringList normalizedTags(const QStringList &tags) {
  QStringList cleaned;
  for (const QString &tag : tags) {
    const QString value = cleanTag(tag);
    if (!value.isEmpty() && !containsTag(cleaned, value)) {
      cleaned.append(value);
    }
  }
  return cleaned;
}

int chipRowHeight() {
  return smallControlHeight();
}

}
TagChipEditor::TagChipEditor(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("tagChipEditor"));
  m_chipLayout = new ChipFlowLayout(this);
  m_chipLayout->setContentsMargins(0, 0, 0, 0);
  m_chipLayout->setSpacing(6);
  QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
  policy.setHeightForWidth(true);
  setSizePolicy(policy);

  m_inlineInput = new QLineEdit(this);
  m_inlineInput->setObjectName(QStringLiteral("tagChipInlineInput"));
  CommonUi::setStyleVariant(m_inlineInput, StyleVariant::Compact);
  // Explicit height pins the input to chip/button height even if style sizeHint rounds up.
  m_inlineInput->setFixedHeight(chipRowHeight());
  m_inlineInput->setPlaceholderText(QStringLiteral("Add tag…"));
  m_inlineInput->setFixedWidth(110);
  m_inlineInput->hide();
  connect(m_inlineInput, &QLineEdit::returnPressed, this, &TagChipEditor::commitInlineInput);
  connect(m_inlineInput, &QLineEdit::textChanged, this, [this](const QString &text) {
    if (text.contains(',')) {
      commitInlineInput();
    }
  });

  m_addButton = new QPushButton(QStringLiteral("+ Tag"), this);
  m_addButton->setObjectName(QStringLiteral("tagChipAdd"));
  m_addButton->setCursor(Qt::PointingHandCursor);
  m_addButton->setFixedHeight(chipRowHeight());
  // The soft compact surface makes the add action easy to spot without an
  // outline around the pill.
  setStyleVariant(m_addButton, StyleVariant::DashedAdd);
  setCompact(m_addButton);
  m_addButton->hide();
  connect(m_addButton, &QPushButton::clicked, this, &TagChipEditor::openSuggestionPopup);

  // The editor owns undo for its own edits, independent of the parent dialog's
  // history; the inline input keeps text undo and is handled by the filter.
  QList<QPair<QKeySequence, void (TagChipEditor::*)()>> historyKeys;
  for (const QKeySequence &sequence : QKeySequence::keyBindings(QKeySequence::Undo)) {
    historyKeys.append({sequence, &TagChipEditor::undo});
  }
  QList<QKeySequence> redoKeys = QKeySequence::keyBindings(QKeySequence::Redo);
  // Some themes only bind Ctrl+Y for redo; the desktop convention here is
  // Ctrl+Shift+Z, so it is always accepted.
  const QKeySequence shiftRedo(QStringLiteral("Ctrl+Shift+Z"));
  if (!redoKeys.contains(shiftRedo)) {
    redoKeys.append(shiftRedo);
  }
  for (const QKeySequence &sequence : redoKeys) {
    historyKeys.append({sequence, &TagChipEditor::redo});
  }
  for (const auto &[sequence, slot] : historyKeys) {
    auto *shortcut = new QShortcut(sequence, this);
    shortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(shortcut, &QShortcut::activated, this, slot);
  }
  m_inlineInput->installEventFilter(this);

  rebuild();
}

bool TagChipEditor::eventFilter(QObject *watched, QEvent *event) {
  if (watched != m_inlineInput || event->type() != QEvent::KeyPress) {
    return QWidget::eventFilter(watched, event);
  }
  // The line edit handles Ctrl+Z as text undo itself; once the input is empty
  // the last edit left to revert is a tag add/remove.
  if (!m_inlineInput->text().isEmpty()) {
    return QWidget::eventFilter(watched, event);
  }
  const auto *key = static_cast<const QKeyEvent *>(event);
  if (canRedo() && (key->matches(QKeySequence::Redo) ||
                    QKeySequence(key->keyCombination()) ==
                        QKeySequence(QStringLiteral("Ctrl+Shift+Z")))) {
    redo();
    return true;
  }
  if (canUndo() && key->matches(QKeySequence::Undo)) {
    undo();
    return true;
  }
  return QWidget::eventFilter(watched, event);
}

QWidget *TagChipEditor::createChip(const QString &tag) {
  const TagStyle style = getTagStyle(tag);

  auto *chip = new QFrame(this);
  chip->setObjectName(QStringLiteral("tagChip"));
  chip->setProperty("tag", tag);
  chip->setFixedHeight(chipRowHeight());
  // The tag's palette is data, so it arrives as an instance fill. The shared
  // panel painter adds a soft inset shade without outlining the chip.
  CommonUi::setInstanceColors(chip, style.bg);
  CommonUi::setInstanceRadius(chip, qMax(0, currentThemeConfig().cornerRadiusPx - 1));

  auto *layout = new QHBoxLayout(chip);
  layout->setContentsMargins(7, 0, 3, 0);
  layout->setSpacing(2);

  auto *label = new QLabel(tag, chip);
  CommonUi::setTextStyle(label, {ColorRole::SecondaryText, FontScale::Xs, true});
  CommonUi::setInstanceColors(label, QColor(), QColor(), style.text);
  layout->addWidget(label, 0, Qt::AlignVCenter);

  if (m_editable) {
    auto *removeButton = new QToolButton(chip);
    removeButton->setObjectName(QStringLiteral("tagChipRemove"));
    removeButton->setIcon(Icons::themeIcon(
        {QStringLiteral("window-close"), QStringLiteral("dialog-close")},
        QStyle::SP_TitleBarCloseButton));
    removeButton->setIconSize(QSize(10, 10));
    removeButton->setToolTip(QStringLiteral("Remove tag %1").arg(tag));
    removeButton->setCursor(Qt::PointingHandCursor);
    removeButton->setAutoRaise(true);
    removeButton->setFixedSize(18, 18);
    // A glyph on the chip, not a button: no fill, no border, in the chip's ink.
    makeFlat(removeButton);
    setInstanceColors(removeButton, QColor(), QColor(), style.text);
    connect(removeButton, &QToolButton::clicked, this, [this, tag]() { removeTag(tag); });
    layout->addWidget(removeButton, 0, Qt::AlignVCenter);
  }

  return chip;
}

void TagChipEditor::rebuild() {
  while (QLayoutItem *item = m_chipLayout->takeAt(0)) {
    QWidget *widget = item->widget();
    // The input and add button are persistent children; only chips are
    // recreated.
    if (widget && widget != m_inlineInput && widget != m_addButton) {
      widget->hide();
      widget->deleteLater();
    }
    delete item;
  }

  for (const QString &tag : m_tags) {
    m_chipLayout->addWidget(createChip(tag));
  }

  const bool showInput = m_editable && m_allowCustomTags;
  const bool showAddButton = m_editable && !m_suggestions.isEmpty();
  m_inlineInput->setVisible(showInput);
  m_addButton->setVisible(showAddButton);
  if (showInput) {
    m_chipLayout->addWidget(m_inlineInput);
  }
  if (showAddButton) {
    m_chipLayout->addWidget(m_addButton);
  }
  m_chipLayout->invalidate();
  updateGeometry();
}

void TagChipEditor::setTags(const QStringList &tags) {
  const QStringList cleaned = normalizedTags(tags);
  // A model refresh that carries the tags already on screen is not a new edit
  // context: leave the chips and history alone so it cannot flicker.
  if (cleaned == m_tags) {
    return;
  }
  // An external sync (a different item's tags) starts a new edit history: an
  // undo must never restore the tags of whatever the editor showed before.
  m_history.clear();
  m_tags = cleaned;
  rebuild();
}

void TagChipEditor::applyTags(const QStringList &tags) {
  const QStringList cleaned = normalizedTags(tags);
  if (cleaned == m_tags) {
    return;
  }
  m_tags = cleaned;
  rebuild();
}

void TagChipEditor::setSuggestions(const QStringList &suggestions) {
  m_suggestions.clear();
  for (const QString &suggestion : suggestions) {
    const QString value = cleanTag(suggestion);
    if (!value.isEmpty()) {
      m_suggestions.append(value);
    }
  }
  rebuild();
}

void TagChipEditor::setAllowCustomTags(bool allowed) {
  if (m_allowCustomTags == allowed) {
    return;
  }
  m_allowCustomTags = allowed;
  rebuild();
}

void TagChipEditor::setEditable(bool editable) {
  if (m_editable == editable) {
    return;
  }
  m_editable = editable;
  rebuild();
}

bool TagChipEditor::insertTag(const QString &tag) {
  const QString value = cleanTag(tag);
  if (value.isEmpty() || containsTag(m_tags, value)) {
    return false;
  }
  m_tags.append(value);
  rebuild();
  return true;
}

bool TagChipEditor::deleteTag(const QString &tag) {
  for (int i = m_tags.size() - 1; i >= 0; --i) {
    if (m_tags.at(i).compare(tag, Qt::CaseInsensitive) == 0) {
      m_tags.removeAt(i);
      rebuild();
      return true;
    }
  }
  return false;
}

bool TagChipEditor::addTag(const QString &tag) {
  const QStringList before = m_tags;
  if (!insertTag(tag)) {
    return false;
  }
  m_history.push(before);
  emit tagsChanged(m_tags);
  return true;
}

void TagChipEditor::undo() {
  if (!m_history.canUndo()) {
    return;
  }
  m_tags = m_history.undo(m_tags);
  rebuild();
  emit tagsChanged(m_tags);
}

void TagChipEditor::redo() {
  if (!m_history.canRedo()) {
    return;
  }
  m_tags = m_history.redo(m_tags);
  rebuild();
  emit tagsChanged(m_tags);
}

void TagChipEditor::setMaxRowWidth(int width) {
  const int capped = qMax(0, width);
  if (m_chipLayout->maxRowWidth() == capped) {
    return;
  }
  m_chipLayout->setMaxRowWidth(capped);
  updateGeometry();
}

int TagChipEditor::maxRowWidth() const {
  return m_chipLayout->maxRowWidth();
}

QSize TagChipEditor::sizeHint() const {
  QSize hint = m_chipLayout->sizeHint();
  const int cap = m_chipLayout->maxRowWidth();
  if (cap > 0 && hint.width() > cap) {
    hint.setWidth(cap);
    hint.setHeight(m_chipLayout->heightForWidth(cap));
  }
  return hint;
}

int TagChipEditor::heightForWidth(int width) const {
  return m_chipLayout->heightForWidth(width);
}

bool TagChipEditor::removeTag(const QString &tag) {
  const QStringList before = m_tags;
  if (!deleteTag(tag)) {
    return false;
  }
  m_history.push(before);
  emit tagsChanged(m_tags);
  return true;
}

void TagChipEditor::commitInlineInput() {
  if (!m_editable || !m_allowCustomTags) {
    return;
  }
  const QStringList parts = m_inlineInput->text().split(',', Qt::SkipEmptyParts);
  const QStringList before = m_tags;
  bool changed = false;
  for (const QString &part : parts) {
    changed = insertTag(part) || changed;
  }
  m_inlineInput->clear();
  if (!changed) {
    return;
  }
  // One line typed as "alpha,beta" is one edit, so one undo removes both.
  m_history.push(before);
  emit tagsChanged(m_tags);
  m_inlineInput->setFocus();
}

void TagChipEditor::openSuggestionPopup() {
  auto *popup = new TagPopupBox(m_suggestions, m_tags, this);
  connect(popup, &TagPopupBox::tagsChanged, this, [this](const QStringList &tags) {
    if (tags == m_tags) {
      return;
    }
    const QStringList before = m_tags;
    applyTags(tags);
    m_history.push(before);
    emit tagsChanged(m_tags);
  });

  const QPoint globalPos = m_addButton->mapToGlobal(QPoint(0, m_addButton->height() + 2));
  popup->adjustSize();
  const QScreen *screen = QGuiApplication::screenAt(globalPos);
  if (!screen) {
    screen = m_addButton->screen();
  }
  QPoint popupPos = globalPos;
  if (screen) {
    const QRect available = screen->availableGeometry();
    const int maxX = qMax(available.left(), available.right() - popup->width() + 1);
    const int maxY = qMax(available.top(), available.bottom() - popup->height() + 1);
    popupPos.setX(qBound(available.left(), popupPos.x(), maxX));
    popupPos.setY(qBound(available.top(), popupPos.y(), maxY));
  }
  popup->move(popupPos);
  popup->show();
  popup->focusSearch();
}

}
