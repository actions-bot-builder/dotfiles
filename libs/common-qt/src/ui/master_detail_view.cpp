#include "common-qt/master_detail_view.h"

#include "common-qt/multi_token_filter_proxy_model.h"
#include "common-qt/persisted_splitter.h"
#include "common-qt/search_bar.h"
#include "common-qt/search_line_edit.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QItemSelectionModel>
#include <QSortFilterProxyModel>

namespace CommonUi {

namespace {
constexpr int kFilterDebounceMs = 120;
}
MasterDetailView::MasterDetailView(QWidget *parent) : QWidget(parent) {
  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(8);

  m_searchLayout = new QHBoxLayout();
  m_searchLayout->setContentsMargins(0, 0, 0, 0);
  m_searchLayout->setSpacing(8);

  m_search = new SearchBar(this);
  m_search->setDebounceInterval(kFilterDebounceMs);
  m_searchLayout->addWidget(m_search, 1);
  rootLayout->addLayout(m_searchLayout);

  connect(m_search, &SearchLineEdit::filterQueued, this, [this]() {
    emit filterChanged(m_search->text());
  });

  m_splitter = new PersistedSplitter(Qt::Horizontal, this);
  m_listPane = new QWidget(m_splitter);
  m_listPaneLayout = new QVBoxLayout(m_listPane);
  m_listPaneLayout->setContentsMargins(0, 0, 0, 0);
  m_listPaneLayout->setSpacing(4);
  m_list = new QListView(m_listPane);
  m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
  m_listPaneLayout->addWidget(m_list, 1);
  m_splitter->addWidget(m_listPane);

  m_detail = new QWidget(m_splitter);
  m_detailLayout = new QVBoxLayout(m_detail);
  m_detailLayout->setContentsMargins(0, 0, 0, 0);
  m_detailLayout->setSpacing(6);
  m_splitter->addWidget(m_detail);

  rootLayout->addWidget(m_splitter, 1);
}

MasterDetailView::~MasterDetailView() = default;

void MasterDetailView::setModel(QAbstractItemModel *model) {
  QObject::disconnect(m_currentRowConnection);
  m_list->setModel(model);
  if (model && m_list->selectionModel()) {
    m_currentRowConnection =
        connect(m_list->selectionModel(), &QItemSelectionModel::currentRowChanged,
                this, &MasterDetailView::currentChanged);
  }
}

void MasterDetailView::addSearchWidget(QWidget *widget) {
  if (!widget) {
    return;
  }
  if (qobject_cast<QAbstractButton *>(widget) && widget->cursor().shape() == Qt::ArrowCursor) {
    widget->setCursor(Qt::PointingHandCursor);
  }
  m_searchLayout->addWidget(widget);
}

void MasterDetailView::setSearchRowContentsMargins(const QMargins &margins) {
  m_searchLayout->setContentsMargins(margins);
}

void MasterDetailView::setDetailWidget(QWidget *widget) {
  if (!widget) {
    return;
  }
  widget->setParent(m_detail);
  m_detailLayout->addWidget(widget, 1);
}

void MasterDetailView::setSearchPlaceholder(const QString &text) {
  m_search->setPlaceholderText(text);
}

void MasterDetailView::setFilterDebounceInterval(int msec) {
  m_search->setDebounceInterval(msec);
}

void MasterDetailView::setInitialSplitterSizes(const QList<int> &sizes) {
  m_initialSizes = sizes;
  if (!m_persistenceEnabled) {
    m_splitter->setDefaultSizes(sizes);
  }
}

QLabel *MasterDetailView::statusLabel() {
  if (!m_statusLabel) {
    m_statusLabel = new QLabel(m_listPane);
    setStyleVariant(m_statusLabel, StyleVariant::Muted);
    m_listPaneLayout->addWidget(m_statusLabel);
  }
  return m_statusLabel;
}

SearchListController *MasterDetailView::installController(
    const SearchListController::Options &options) {
  if (!m_controller) {
    m_controller = new SearchListController(m_search, m_list, this);
  }
  m_controller->setOptions(options);
  return m_controller;
}

void MasterDetailView::enableDefaultFilterPipeline(const QString &statusFormat) {
  auto *label = statusLabel();

  const auto updateStatus = [this, label, statusFormat]() {
    QAbstractItemModel *model = m_list->model();
    int matched = model ? model->rowCount() : 0;
    int total = matched;
    if (auto *proxy = qobject_cast<QSortFilterProxyModel *>(model)) {
      total = proxy->sourceModel() ? proxy->sourceModel()->rowCount() : matched;
    }
    label->setText(statusFormat.arg(matched).arg(total));
  };

  connect(this, &MasterDetailView::filterChanged, this,
          [this, updateStatus](const QString &query) {
            QAbstractItemModel *model = m_list->model();
            // MultiTokenFilterProxyModel reads its own token list; the
            // regex-based setFilterFixedString() from the base class would be
            // ignored by its filterAcceptsRow().
            if (auto *tokens = qobject_cast<MultiTokenFilterProxyModel *>(model)) {
              tokens->setSearchText(query);
            } else if (auto *proxy = qobject_cast<QSortFilterProxyModel *>(model)) {
              proxy->setFilterFixedString(query);
            }
            updateStatus();
          });
  updateStatus();
}

bool MasterDetailView::flushFilter() {
  if (!m_search->flushFilter()) {
    return false;
  }
  emit filterChanged(m_search->text());
  return true;
}

void MasterDetailView::enableStatePersistence(const QString &appName,
                                              const QString &stateKey) {
  m_persistenceEnabled = true;
  m_splitter->setDefaultSizes(m_initialSizes);
  m_splitter->enablePersistence(appName, stateKey, QStringLiteral("master_detail.json"));
}

}
