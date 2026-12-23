#include "common-qt/tag_popup.h"
#include "common-qt/popover_card.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QMargins>

namespace CommonUi {

namespace {
/// A filter entry is a list row, not a button: its label starts at the left
/// edge, and its size is the dense one the style gives the `compact` variant.
void makeListEntry(QWidget *button) {
  button->setProperty(StyleProperties::TextAlign, static_cast<int>(Qt::AlignLeft));
  setStyleVariant(button, StyleVariant::Compact);
}

QWidget *makePopupDivider(QWidget *parent) {
  // Keep the separation as whitespace; the popup no longer draws an outline
  // between its tag rows.
  auto *divider = new QWidget(parent);
  divider->setObjectName(QStringLiteral("popupDivider"));
  divider->setFixedHeight(1);
  divider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  setStyleVariant(divider, StyleVariant::Flat);
  return divider;
}
}
SelectionPopupBox::SelectionPopupBox(const QStringList &items, const QStringList &selectedItems,
                                     QWidget *parent, bool singleSelection, const QString &title,
                                     const QString &searchPlaceholder, bool showClearOption,
                                     const QString &clearOptionLabel, int sentinelItemCount)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), m_titleText(title),
      m_selected(selectedItems), m_sentinelItemCount(qMax(0, sentinelItemCount)),
      m_singleSelection(singleSelection) {
  setAttribute(Qt::WA_DeleteOnClose);
  setAttribute(Qt::WA_TranslucentBackground);

  QStringList orderedItems;
  if (m_sentinelItemCount > 0) {
    // Filter popups pin their leading sentinel entries, so the caller's order
    // (sentinel first, then tags) must survive regardless of what is selected.
    orderedItems = items;
  } else {
    for (const QString &item : items) {
      if (m_selected.contains(item, Qt::CaseInsensitive)) {
        if (!orderedItems.contains(item, Qt::CaseInsensitive)) {
          orderedItems.append(item);
        }
      }
    }
    for (const QString &item : items) {
      if (!orderedItems.contains(item, Qt::CaseInsensitive)) {
        orderedItems.append(item);
      }
    }
  }
  m_items = reorderItems(orderedItems);

  auto *rootLayout = new QVBoxLayout(this);
  // The popup paints its own rounded surface, so the content keeps a clear
  // margin from its inset shade instead of touching it.
  const int margin = scalePx(8);
  rootLayout->setContentsMargins(margin, margin, margin, margin);
  rootLayout->setSpacing(scalePx(6));

  QLabel *headerLabel = nullptr;
  if (!title.isEmpty()) {
    headerLabel = new QLabel(title, this);
    setTextStyle(headerLabel, TextStyles::Section);
    // The heading sits a hair inside the rows below it, as the sheet's
    // `padding: 0 @space-2` did.
    headerLabel->setIndent(scalePx(2));
    rootLayout->addWidget(headerLabel);
  }

  m_search = new QLineEdit(this);
  m_search->setObjectName("tagPopupSearch");
  m_search->setPlaceholderText(searchPlaceholder);
  setStyleVariant(m_search, StyleVariant::Compact);
  // The field used to be created but never added to the layout, so it floated
  // over the first entry at its own geometry instead of spanning the popup.
  m_search->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  rootLayout->addWidget(m_search);
  rootLayout->addSpacing(scalePx(4));

  auto *scrollArea = new QScrollArea(this);
  scrollArea->setWidgetResizable(true);
  // The popup already has its own rounded surface; a framed scroll area inside
  // it would draw a second panel around the entries.
  CommonUi::makeFlat(scrollArea);

  auto *container = new QWidget(scrollArea);
  auto *containerLayout = new QVBoxLayout(container);
  containerLayout->setContentsMargins(0, 0, 0, 0);
  containerLayout->setSpacing(scalePx(4));

  if (showClearOption) {
    auto *clearButton = new QPushButton(clearOptionLabel, container);
    clearButton->setObjectName("allTagsOption");
    clearButton->setCursor(Qt::PointingHandCursor);
    makeListEntry(clearButton);
    connect(clearButton, &QPushButton::clicked, this, [this]() {
      m_selected.clear();
      m_initialSelectionChanged = true;
      for (auto it = m_buttons.cbegin(); it != m_buttons.cend(); ++it) {
        updateButtonVisual(it.key());
      }
      close();
    });
    m_buttons.insert(QString(), clearButton);
    containerLayout->addWidget(clearButton);
    updateButtonVisual(QString());

    containerLayout->addWidget(makePopupDivider(container));
  }

  for (int i = 0; i < m_items.size(); ++i) {
    const QString &item = m_items.at(i);
    auto *btn = new QPushButton(item, container);
    btn->setObjectName(item);
    btn->setCursor(Qt::PointingHandCursor);
    makeListEntry(btn);
    connect(btn, &QPushButton::clicked, this, [this, item]() { toggleItem(item); });

    m_buttons.insert(item, btn);
    containerLayout->addWidget(btn);
    updateButtonVisual(item);

    // A leading sentinel ("NO TAGS") gets a rule after it so it reads as a
    // separate pseudo-entry, not as the first real filter.
    if (i < m_sentinelItemCount && i + 1 < m_items.size()) {
      containerLayout->addWidget(makePopupDivider(container));
    }
  }

  connect(m_search, &QLineEdit::textChanged, this, [this](const QString &query) {
    const QString foldedQuery = query.trimmed().toCaseFolded();
    for (auto it = m_buttons.cbegin(); it != m_buttons.cend(); ++it) {
      if (it.key().isEmpty()) {
        continue;
      }
      it.value()->setVisible(it.key().toCaseFolded().contains(foldedQuery));
    }
  });

  connect(m_search, &QLineEdit::returnPressed, this, [this]() {
    if (m_search->text().trimmed().isEmpty() && m_selected.isEmpty() && !m_items.isEmpty()) {
      toggleItem(m_items.first());
      return;
    }
    for (const QString &item : m_items) {
      QPushButton *btn = m_buttons.value(item, nullptr);
      if (btn && btn->isVisible()) {
        toggleItem(item);
        return;
      }
    }
  });

  if (m_items.isEmpty()) {
    auto *emptyLabel = new QLabel("No options available.", container);
    setTextStyle(emptyLabel, CommonUi::TextStyles::Caption);
    containerLayout->addWidget(emptyLabel);
  }

  containerLayout->addStretch(1);
  scrollArea->setWidget(container);
  // After setWidget(): QScrollArea turns autoFillBackground on for the widget
  // it is given, which would paint the window colour over the popup's card.
  CommonUi::makeFlat(container);
  rootLayout->addWidget(scrollArea);

  const QMargins popupMargins = rootLayout->contentsMargins();
  int contentHeight = containerLayout->sizeHint().height() + scalePx(16);
  contentHeight += popupMargins.top() + popupMargins.bottom();
  contentHeight += rootLayout->spacing() * (rootLayout->count() - 1);
  contentHeight += scalePx(4) + m_search->sizeHint().height() + 2 * scrollArea->frameWidth();
  if (headerLabel) {
    contentHeight += headerLabel->sizeHint().height();
  }
  const int calculatedHeight = std::min(320, std::max(100, contentHeight));
  resize(190, calculatedHeight);

  QTimer::singleShot(0, this, &SelectionPopupBox::focusSearch);
}

QStringList SelectionPopupBox::reorderItems(const QStringList &items) const {
  return items;
}

void SelectionPopupBox::paintEvent(QPaintEvent *event) {
  Q_UNUSED(event);
  paintPopoverFrame(this, QColor());
}

void SelectionPopupBox::focusSearch() {
  if (m_search) {
    m_search->setFocus();
    m_search->selectAll();
  }
}

void SelectionPopupBox::showEvent(QShowEvent *event) {
  QFrame::showEvent(event);
  focusSearch();
}

void SelectionPopupBox::toggleItem(const QString &item) {
  if (m_singleSelection) {
    if (m_selected.contains(item, Qt::CaseInsensitive)) {
      m_selected.clear();
    } else {
      m_selected = {item};
    }
    m_initialSelectionChanged = true;
    for (auto it = m_buttons.cbegin(); it != m_buttons.cend(); ++it) {
      updateButtonVisual(it.key());
    }
    close();
    return;
  }

  bool alreadySelected = false;
  for (int i = m_selected.size() - 1; i >= 0; --i) {
    if (m_selected[i].compare(item, Qt::CaseInsensitive) == 0) {
      m_selected.removeAt(i);
      alreadySelected = true;
    }
  }
  if (!alreadySelected) {
    m_selected.append(item);
  }

  updateButtonVisual(item);
  emit selectionChanged(m_selected);
}

void SelectionPopupBox::updateButtonVisual(const QString &item) {
  QPushButton *btn = m_buttons.value(item, nullptr);
  if (!btn) {
    return;
  }

  const bool isSelected =
      item.isEmpty() ? m_selected.isEmpty() : m_selected.contains(item, Qt::CaseInsensitive);
  btn->setIcon(isSelected ? checkmarkIcon() : QIcon());

  // Every real tag carries the same deterministic palette as the tag chips, so
  // the filter menu and the chips identify a tag by colour. The colours are the
  // instance's; the fill, inset shade, radius and hover lift stay the style's.
  // The clear option has no tag name and keeps the neutral surface.
  if (item.isEmpty() && isSelected) {
    setInstanceColors(btn, tintedSurface(themeColor(ColorRole::Success), 0.16), QColor(),
                      themeColor(ColorRole::SuccessText));
  } else if (item.isEmpty()) {
    QColor fill = themeColor(ColorRole::Surface);
    // The row is ghosted a little, as the sheet's `rgba(..., 150)` was.
    fill.setAlpha(150);
    setInstanceColors(btn, fill, QColor(), themeColor(ColorRole::SecondaryText));
  } else {
    const TagStyle style = getTagStyle(item);
    QColor fill = style.bg;
    if (!isSelected) {
      fill.setAlpha(150);
    }
    setInstanceColors(btn, fill, QColor(), style.text);
  }
}

void SelectionPopupBox::hideEvent(QHideEvent *event) {
  if (m_initialSelectionChanged) {
    m_initialSelectionChanged = false;
    emit selectionChanged(m_selected);
  }
  QFrame::hideEvent(event);
}

TagPopupBox::TagPopupBox(const QStringList &availableTags, const QStringList &selectedTags,
                         QWidget *parent, bool singleSelection, const QString &title,
                         int sentinelItemCount, bool showAllOption)
    : SelectionPopupBox(normalizeTags(availableTags), normalizeTags(selectedTags), parent,
                        singleSelection, title, QStringLiteral("Filter tags"),
                        showAllOption, QStringLiteral("All Tags"), sentinelItemCount) {
  connect(this, &SelectionPopupBox::selectionChanged, this, &TagPopupBox::tagsChanged);
}

QStringList TagPopupBox::reorderItems(const QStringList &items) const {
  if (!m_titleText.contains("Filter", Qt::CaseInsensitive) || items.isEmpty()) {
    return items;
  }
  // items.first() is the caller's special option (e.g. "NO TAGS"); the tag
  // names that follow are normalised by normalizeTags() in the same pass.
  QStringList reordered{items.first()};
  reordered.append(sortTagList(items.mid(1)));
  return reordered;
}

}
