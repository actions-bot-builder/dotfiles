#pragma once

#include <common-qt/search_line_edit.h>

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

namespace CommonUi {

/// Reusable search and filter toolbar combining a debounced SearchLineEdit,
/// filter toggle checkboxes, and a match count label.
class SearchFilterHeader : public QWidget {
public:
  explicit SearchFilterHeader(QWidget *parent = nullptr) : QWidget(parent) {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(6);

    auto *searchRow = new QHBoxLayout();
    searchRow->setContentsMargins(0, 0, 0, 0);
    searchRow->setSpacing(8);

    m_search = new SearchLineEdit(this);
    searchRow->addWidget(m_search, 1);
    m_searchRowLayout = searchRow;

    root->addLayout(searchRow);

    auto *filterRow = new QHBoxLayout();
    filterRow->setContentsMargins(0, 0, 0, 0);
    filterRow->setSpacing(12);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName("searchHeaderStatusLabel");
    filterRow->addWidget(m_statusLabel);
    filterRow->addStretch(1);
    m_filterRowLayout = filterRow;

    root->addLayout(filterRow);
  }

  SearchLineEdit *searchEdit() const { return m_search; }
  QHBoxLayout *searchRowLayout() const { return m_searchRowLayout; }
  QHBoxLayout *filterRowLayout() const { return m_filterRowLayout; }
  QLabel *statusLabel() const { return m_statusLabel; }

  void setSearchPlaceholder(const QString &placeholder) {
    m_search->setPlaceholderText(placeholder);
  }

  void setFilterDebounceInterval(int msec) {
    m_search->setDebounceInterval(msec);
  }

  void setStatusText(const QString &text) {
    m_statusLabel->setText(text);
  }

  QCheckBox *addOptionCheckbox(const QString &text, bool defaultChecked = true,
                               const QString &tooltip = QString()) {
    auto *cb = new QCheckBox(text, this);
    cb->setChecked(defaultChecked);
    if (!tooltip.isEmpty()) {
      cb->setToolTip(tooltip);
    }
    m_filterRowLayout->insertWidget(m_filterRowLayout->count() - 2, cb);
    return cb;
  }

  void addSearchWidget(QWidget *widget) {
    if (widget) {
      m_searchRowLayout->addWidget(widget);
    }
  }

private:
  SearchLineEdit *m_search = nullptr;
  QHBoxLayout *m_searchRowLayout = nullptr;
  QHBoxLayout *m_filterRowLayout = nullptr;
  QLabel *m_statusLabel = nullptr;
};

}