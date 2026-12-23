#pragma once

#include <common-qt/dialog_helpers.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/theme.h>

#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QListWidgetItem>
#include <QPushButton>
#include <QVBoxLayout>
#include <functional>
#include <optional>
#include <utility>

namespace CommonUi {

/// Generic searchable item selector with debounced filtering, list rendering,
/// and double-click / Enter / button selection workflows.
template <typename T>
class SearchableItemPickerDialog : public QDialog {
public:
  using ItemRenderer = std::function<void(QListWidgetItem *item, const T &entity)>;
  using FilterPredicate = std::function<bool(const T &entity, const QString &query)>;
  using KeyExtractor = std::function<QString(const T &entity)>;

  SearchableItemPickerDialog(const QString &title, const QList<T> &items,
                             ItemRenderer renderer, FilterPredicate filter,
                             KeyExtractor keyOf = nullptr, QWidget *parent = nullptr)
      : QDialog(parent), m_items(items), m_renderer(std::move(renderer)),
        m_filter(std::move(filter)), m_keyOf(std::move(keyOf)) {
    auto *layout = initDialog(this, title, 520, 440);

    m_search = new SearchLineEdit(this);
    m_search->setPlaceholderText(QStringLiteral("Search..."));
    m_search->setDebounceInterval(80);
    connect(m_search, &SearchLineEdit::filterQueued, this,
            [this]() { refilter(m_search->text()); });
    layout->addWidget(m_search);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    connect(m_list, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
      if (item) {
        commitSelection(item);
      }
    });
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
      if (item) {
        commitSelection(item);
      }
    });
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this]() {
      m_acceptBtn->setEnabled(m_list->currentItem() != nullptr);
    });
    layout->addWidget(m_list, 1);

    m_acceptBtn = addDialogButtons(layout, this, QStringLiteral("Select"));
    m_acceptBtn->setEnabled(false);
    connect(m_acceptBtn, &QPushButton::clicked, this, [this]() {
      if (auto *cur = m_list->currentItem()) {
        commitSelection(cur);
      }
    });
    connect(m_search, &QLineEdit::returnPressed, this, [this]() {
      m_search->flushFilter();
      refilter(m_search->text());
      if (auto *cur = m_list->currentItem()) {
        commitSelection(cur);
      } else if (m_list->count() > 0) {
        commitSelection(m_list->item(0));
      }
    });

    refilter(QString());
  }

  std::optional<T> selectedItem() const { return m_selected; }
  QString selectedKey() const { return m_selectedKey; }

private:
  void commitSelection(QListWidgetItem *item) {
    const int idx = item->data(Qt::UserRole).toInt();
    if (idx >= 0 && idx < m_items.size()) {
      m_selected = m_items[idx];
      m_selectedKey = m_keyOf ? m_keyOf(*m_selected) : item->data(Qt::UserRole + 1).toString();
      accept();
    }
  }

  void refilter(const QString &query) {
    m_list->clear();
    for (int i = 0; i < m_items.size(); ++i) {
      const T &item = m_items[i];
      if (!query.trimmed().isEmpty() && m_filter && !m_filter(item, query)) {
        continue;
      }
      auto *listItem = new QListWidgetItem(m_list);
      listItem->setData(Qt::UserRole, i);
      if (m_keyOf) {
        listItem->setData(Qt::UserRole + 1, m_keyOf(item));
      }
      if (m_renderer) {
        m_renderer(listItem, item);
      }
    }
    m_acceptBtn->setEnabled(m_list->currentItem() != nullptr);
  }

  QList<T> m_items;
  ItemRenderer m_renderer;
  FilterPredicate m_filter;
  KeyExtractor m_keyOf;

  SearchLineEdit *m_search = nullptr;
  QListWidget *m_list = nullptr;
  QPushButton *m_acceptBtn = nullptr;
  std::optional<T> m_selected;
  QString m_selectedKey;
};

}