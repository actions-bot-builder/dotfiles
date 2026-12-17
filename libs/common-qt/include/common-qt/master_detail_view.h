#pragma once

#include <common-qt/persisted_splitter.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_list_controller.h>

#include <QList>
#include <QMetaObject>
#include <QMargins>
#include <QString>
#include <QWidget>

class QAbstractItemModel;
class QHBoxLayout;
class QLabel;
class QListView;
class QSplitter;
class QVBoxLayout;

namespace CommonUi {

/// "Filter + list + preview" layout with debounced search, list view, splitter, detail pane.
/// Splitter proportions persisted per machine.
class MasterDetailView : public QWidget {
  Q_OBJECT
public:
  explicit MasterDetailView(QWidget *parent = nullptr);
  ~MasterDetailView() override;

  void setModel(QAbstractItemModel *model);

  SearchLineEdit *searchEdit() const { return m_search; }
  SearchBar *searchBar() const { return m_search; }
  QListView *listView() const { return m_list; }
  QSplitter *splitter() const { return m_splitter; }
  QWidget *detailContainer() const { return m_detail; }

  void addSearchWidget(QWidget *widget);
  /// Sets the outer margins around the search row without moving either pane.
  void setSearchRowContentsMargins(const QMargins &margins);
  void setDetailWidget(QWidget *widget);
  void setSearchPlaceholder(const QString &text);
  void setFilterDebounceInterval(int msec); // default 120 ms
  void setInitialSplitterSizes(const QList<int> &sizes);

  /// Restores saved proportions; persists later drags.
  void enableStatePersistence(const QString &appName,
                              const QString &stateKey = QStringLiteral("main"));

  bool flushFilter();

  /// Right-aligned status label under the list (created on first use).
  QLabel *statusLabel();

  /// Installs keyboard handling (typing, Up/Down, Enter) on search field and list.
  SearchListController *installController(const SearchListController::Options &options = {});

  /// Default pipeline: filterChanged drives proxy model; status label shows matched/total.
  /// If model isn't QSortFilterProxyModel, only status label is wired.
  void enableDefaultFilterPipeline(
      const QString &statusFormat = QStringLiteral("Showing %1 of %2"));

signals:
  void filterChanged(const QString &query);
  void currentChanged(const QModelIndex &current,
                      const QModelIndex &previous);

private:
  SearchBar *m_search = nullptr;
  QListView *m_list = nullptr;
  QWidget *m_listPane = nullptr;
  QVBoxLayout *m_listPaneLayout = nullptr;
  QLabel *m_statusLabel = nullptr;
  SearchListController *m_controller = nullptr;
  PersistedSplitter *m_splitter = nullptr;
  QWidget *m_detail = nullptr;
  QVBoxLayout *m_detailLayout = nullptr;
  QHBoxLayout *m_searchLayout = nullptr;

  QList<int> m_initialSizes;
  bool m_persistenceEnabled = false;
  QMetaObject::Connection m_currentRowConnection;
};

}
