#pragma once

#include <common-qt/debouncer.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/search_list_controller.h>
#include <common-qt/theme.h>

#include <QAbstractItemView>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QListWidget>
#include <QListWidgetItem>
#include <QModelIndex>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>
#include <optional>
#include <utility>

namespace CommonUi {

/// Debounced search picker with optional thumbnails and callbacks. Uses
/// callbacks because moc cannot process class templates. External search fields
/// support tabbed pickers that share one result list.
template <typename T> class AsyncSearchPickerWidget : public QWidget {
public:
  /// `done` is called with the results and an error message (empty on success).
  using QueryHandler = std::function<void(
      const QString &query, std::function<void(QList<T> results, QString error)> done)>;
  using ItemRenderer = std::function<void(QListWidgetItem *item, const T &value)>;
  using KeyExtractor = std::function<QString(const T &value)>;
  using ValueHandler = std::function<void(const T *value)>;

  explicit AsyncSearchPickerWidget(QWidget *parent = nullptr) : QWidget(parent) {
    m_debouncer = new Debouncer(350, this);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    m_search = new SearchLineEdit(this);
    m_search->setDebounceInterval(0);
    m_search->setPlaceholderText(QStringLiteral("Search…"));
    connect(m_search, &QLineEdit::textChanged, this, [this]() { queueSearch(); });
    connect(m_search, &QLineEdit::returnPressed, this, [this]() { searchNow(); });
    layout->addWidget(m_search);

    m_list = new QListWidget(this);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setIconSize(QSize(44, 60));
    connect(m_list, &QListWidget::itemSelectionChanged, this, [this]() { notifySelection(); });
    connect(m_list, &QListWidget::itemDoubleClicked, this,
            [this](QListWidgetItem *item) { activate(item); });
    layout->addWidget(m_list, 1);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("asyncSearchPickerStatus"));
    m_status->setWordWrap(true);
    setStyleVariant(m_status, StyleVariant::Hint);
    m_status->hide();
    layout->addWidget(m_status);

    m_controller = new SearchListController(m_search, m_list, this);
    connect(m_controller, &SearchListController::activated, this,
            [this](const QModelIndex &) { activate(m_list->currentItem()); });
  }

  void setQueryHandler(QueryHandler handler) { m_query = std::move(handler); }
  void setItemRenderer(ItemRenderer renderer) { m_renderer = std::move(renderer); }
  void setKeyExtractor(KeyExtractor extractor) { m_keyOf = std::move(extractor); }

  /// Called for a row that needs artwork. The owner may already have it cached
  /// and apply it immediately, or start a fetch and later call
  /// applyThumbnail(key, pixmap).
  void setThumbnailRequest(std::function<void(const T &value, const QString &key)> request) {
    m_thumbnailRequest = std::move(request);
  }

  void setSelectionHandler(ValueHandler handler) { m_selectionHandler = std::move(handler); }
  void setActivatedHandler(ValueHandler handler) { m_activatedHandler = std::move(handler); }

  void setDebounceInterval(int msec) { m_debouncer->setInterval(qMax(0, msec)); }
  int debounceInterval() const { return m_debouncer->interval(); }

  void setSearchPlaceholder(const QString &text) { m_search->setPlaceholderText(text); }
  void setSearchVisible(bool visible) { m_search->setVisible(visible); }
  QLineEdit *searchEdit() const { return m_search; }
  QListWidget *resultList() const { return m_list; }

  void setListIconSize(const QSize &size) { m_list->setIconSize(size); }

  /// Grid/icon presentation for cover pickers.
  void setListViewMode(QListView::ViewMode mode, const QSize &gridSize = QSize()) {
    m_list->setViewMode(mode);
    if (gridSize.isValid()) {
      m_list->setGridSize(gridSize);
    }
  }

  /// Optional message under the list while a query runs; empty hides it.
  void setBusyText(const QString &text) { m_busyText = text; }
  void setEmptyText(const QString &text) { m_emptyText = text; }
  void setStatusText(const QString &text) {
    m_status->setText(text);
    m_status->setVisible(!text.isEmpty());
  }
  QString statusText() const { return m_status->text(); }

  /// Registers a field that drives the same result list. Registering one hides
  /// the built-in field, so a tabbed dialog keeps its own search rows.
  void addSearchSource(QLineEdit *input) {
    if (!input || m_searchSources.contains(input)) {
      return;
    }
    if (m_searchSources.isEmpty()) {
      m_search->hide();
    }
    m_searchSources.append(input);
    connect(input, &QLineEdit::textChanged, this, [this, input]() {
      m_activeSource = input;
      queueSearch();
    });
    connect(input, &QLineEdit::returnPressed, this, [this, input]() {
      m_activeSource = input;
      runQuery(input->text());
    });
    if (!m_activeSource) {
      m_activeSource = input;
    }
    m_controller->addSearchSource(input);
  }

  /// Selects the field whose text the next query uses. Call on tab changes.
  void setActiveSearchSource(QLineEdit *input) {
    if (input && m_searchSources.contains(input)) {
      m_activeSource = input;
    }
  }
  QLineEdit *activeSearchSource() const {
    return m_activeSource ? m_activeSource.data() : m_search;
  }

  /// Starts a debounced query with the active field's text.
  void queueSearch() {
    m_debouncer->call([this]() { runQuery(queryText()); });
  }

  /// Runs the query now, flushing a pending debounce.
  void searchNow() { runQuery(queryText()); }

  /// Runs with an explicit term, for callers whose inputs combine into one
  /// query (artist + title).
  void searchFor(const QString &query) { runQuery(query); }

  bool isSearchPending() const { return m_debouncer->isPending(); }

  /// Replaces the result rows. A non-empty preferred key selects that row and
  /// leaves the selection empty when it is missing; otherwise the first row is
  /// selected.
  void setResults(QList<T> values) { applyResults(std::move(values), QString(), true); }

  void setResults(QList<T> values, const QString &preferredKey) {
    m_preferredKey = preferredKey.trimmed();
    applyResults(std::move(values), QString(), true);
  }

  void setPreferredKey(const QString &key) { m_preferredKey = key.trimmed(); }
  QString preferredKey() const { return m_preferredKey; }

  void clearResults() {
    ++m_requestId;
    m_values.clear();
    {
      const QSignalBlocker blocker(m_list);
      m_list->clear();
    }
    setStatusText(QString());
    notifySelection();
  }

  /// Appends rows without clearing existing results or disturbing the current
  /// selection when the list is already populated.
  void appendResults(QList<T> values, const QString &error = QString()) {
    const int startIndex = m_values.size();
    const bool wasEmpty = m_values.isEmpty();
    m_values.reserve(startIndex + values.size());
    {
      const QSignalBlocker blocker(m_list);
      for (T &value : values) {
        m_values.append(std::move(value));
        const T &stored = m_values.constLast();
        auto *item = new QListWidgetItem(m_list);
        if (m_keyOf) {
          item->setData(Qt::UserRole + 1, m_keyOf(stored));
        }
        if (m_renderer) {
          m_renderer(item, stored);
        }
      }

      if (wasEmpty && !m_values.isEmpty()) {
        int row = -1;
        if (!m_preferredKey.isEmpty()) {
          for (int i = 0; i < m_values.size(); ++i) {
            if (m_keyOf && m_keyOf(m_values[i]).compare(m_preferredKey, Qt::CaseInsensitive) == 0) {
              row = i;
              break;
            }
          }
        } else {
          row = 0;
        }
        m_list->setCurrentRow(row);
      } else if (!m_preferredKey.isEmpty() && m_list->currentRow() < 0) {
        for (int i = startIndex; i < m_values.size(); ++i) {
          if (m_keyOf && m_keyOf(m_values[i]).compare(m_preferredKey, Qt::CaseInsensitive) == 0) {
            m_list->setCurrentRow(i);
            break;
          }
        }
      }
    }

    if (!error.isEmpty() && m_values.isEmpty()) {
      setStatusText(error);
    } else if (m_values.isEmpty()) {
      setStatusText(m_emptyText);
    } else {
      setStatusText(QString());
    }

    for (int i = startIndex; i < m_values.size(); ++i) {
      if (m_thumbnailRequest && m_keyOf) {
        m_thumbnailRequest(m_values[i], m_keyOf(m_values[i]));
      }
    }

    if (wasEmpty) {
      notifySelection();
    }
  }

  /// Applies artwork to every row carrying `key` (case-insensitive).
  void applyThumbnail(const QString &key, const QPixmap &pixmap) {
    if (key.isEmpty() || pixmap.isNull()) {
      return;
    }
    for (int row = 0; row < m_list->count(); ++row) {
      QListWidgetItem *item = m_list->item(row);
      if (item && item->data(Qt::UserRole + 1).toString().compare(key, Qt::CaseInsensitive) == 0) {
        item->setIcon(QIcon(pixmap));
        break;
      }
    }
  }

  const T *currentItem() const { return valueAtRow(m_list->currentRow()); }

  std::optional<T> selectedItem() const {
    if (const T *value = currentItem()) {
      return *value;
    }
    return std::nullopt;
  }

  QString selectedKey() const {
    const T *value = currentItem();
    return (value && m_keyOf) ? m_keyOf(*value) : QString();
  }

  int resultCount() const { return m_list->count(); }
  int currentRow() const { return m_list->currentRow(); }

  void setCurrentRow(int row) { m_list->setCurrentRow(row); }

private:
  const T *valueAtRow(int row) const {
    if (row < 0 || row >= m_values.size()) {
      return nullptr;
    }
    return &m_values[row];
  }

  QString queryText() const {
    QLineEdit *source = activeSearchSource();
    return source ? source->text() : QString();
  }

  void runQuery(const QString &query) {
    m_debouncer->cancel();
    const QString trimmed = query.trimmed();

    // With external sources the owner decides what an empty field means: a
    // tabbed picker may have text in another tab's field, or a cover search
    // may combine two fields into this term.
    if (m_searchSources.isEmpty() && trimmed.isEmpty()) {
      clearResults();
      return;
    }
    if (!m_query) {
      return;
    }

    ++m_requestId;
    const qint64 requestId = m_requestId;
    if (!m_busyText.isEmpty()) {
      setStatusText(m_busyText);
    }
    m_query(trimmed, [this, requestId](QList<T> results, QString error) {
      if (requestId != m_requestId) {
        return;
      }
      applyResults(std::move(results), std::move(error), true);
    });
  }

  void applyResults(QList<T> values, const QString &error, bool selectFirst) {
    m_values = std::move(values);
    {
      const QSignalBlocker blocker(m_list);
      m_list->clear();
      for (const T &value : std::as_const(m_values)) {
        auto *item = new QListWidgetItem(m_list);
        if (m_keyOf) {
          item->setData(Qt::UserRole + 1, m_keyOf(value));
        }
        if (m_renderer) {
          m_renderer(item, value);
        }
      }

      int row = -1;
      if (!m_preferredKey.isEmpty()) {
        for (int i = 0; i < m_values.size(); ++i) {
          if (m_keyOf && m_keyOf(m_values[i]).compare(m_preferredKey, Qt::CaseInsensitive) == 0) {
            row = i;
            break;
          }
        }
      } else if (selectFirst && !m_values.isEmpty()) {
        row = 0;
      }
      m_list->setCurrentRow(row);
    }

    if (!error.isEmpty()) {
      setStatusText(error);
    } else if (m_values.isEmpty()) {
      setStatusText(m_emptyText);
    } else {
      setStatusText(QString());
    }

    for (const T &value : std::as_const(m_values)) {
      if (m_thumbnailRequest && m_keyOf) {
        m_thumbnailRequest(value, m_keyOf(value));
      }
    }

    notifySelection();
  }

  void notifySelection() {
    if (m_selectionHandler) {
      m_selectionHandler(currentItem());
    }
  }

  void activate(QListWidgetItem *item) {
    if (!item) {
      return;
    }
    if (const T *value = valueAtRow(m_list->row(item))) {
      if (m_activatedHandler) {
        m_activatedHandler(value);
      }
      return;
    }
    if (m_activatedHandler) {
      m_activatedHandler(nullptr);
    }
  }

  Debouncer *m_debouncer = nullptr;
  SearchLineEdit *m_search = nullptr;
  QListWidget *m_list = nullptr;
  QLabel *m_status = nullptr;
  SearchListController *m_controller = nullptr;
  QList<QPointer<QLineEdit>> m_searchSources;
  QPointer<QLineEdit> m_activeSource;

  QueryHandler m_query;
  ItemRenderer m_renderer;
  KeyExtractor m_keyOf;
  std::function<void(const T &, const QString &)> m_thumbnailRequest;
  ValueHandler m_selectionHandler;
  ValueHandler m_activatedHandler;

  QList<T> m_values;
  QString m_preferredKey;
  QString m_busyText;
  QString m_emptyText = QStringLiteral("No results.");
  qint64 m_requestId = 0;
};

/// A dialog shell around AsyncSearchPickerWidget: title, picker, Select/Cancel.
/// Callers that need extra fields or a custom accept action use the widget
/// directly.
template <typename T> class AsyncSearchPickerDialog : public QDialog {
public:
  using Widget = AsyncSearchPickerWidget<T>;
  using QueryHandler = typename Widget::QueryHandler;

  AsyncSearchPickerDialog(const QString &title, QueryHandler query, QWidget *parent = nullptr)
      : QDialog(parent) {
    auto *root = initDialog(this, title, 720, 620);
    m_picker = new Widget(this);
    m_picker->setQueryHandler(std::move(query));
    root->addWidget(m_picker, 1);

    m_acceptButton = addDialogButtons(root, this, QStringLiteral("Select"));
    m_acceptButton->setEnabled(false);
    m_picker->setSelectionHandler(
        [this](const T *value) { m_acceptButton->setEnabled(value != nullptr); });
    m_picker->setActivatedHandler([this](const T *value) {
      if (value) {
        accept();
      }
    });
    connect(m_acceptButton, &QPushButton::clicked, this, [this]() {
      if (m_picker->currentItem()) {
        accept();
      }
    });
  }

  Widget *picker() const { return m_picker; }
  QPushButton *acceptButton() const { return m_acceptButton; }

  std::optional<T> selectedItem() const { return m_picker->selectedItem(); }
  QString selectedKey() const { return m_picker->selectedKey(); }

  /// Inserts a widget between the result list and the buttons.
  void addOptionsWidget(QWidget *widget) {
    if (!widget) {
      return;
    }
    auto *root = qobject_cast<QVBoxLayout *>(layout());
    if (root) {
      root->insertWidget(root->count() - 1, widget);
    }
  }

private:
  Widget *m_picker = nullptr;
  QPushButton *m_acceptButton = nullptr;
};

}
