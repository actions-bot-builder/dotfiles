#pragma once

#include <QObject>
#include <QPointer>
#include <QVector>

#include <functional>

class QAbstractItemView;
class QLineEdit;
class QModelIndex;

namespace CommonUi {

/// Drives a search field and list as a unified search-list widget.
class SearchListController : public QObject {
  Q_OBJECT
public:
  struct Options {
    /// Up/Down in the search field move the list selection.
    bool searchNavigationMovesSelection = true;
    /// ...and hand focus to the list (false keeps the caret in the search
    /// field, for pickers that filter as you type).
    bool focusListOnSearchNavigation = true;
    /// Up on the first visible row of the list returns to the search field.
    bool listUpToSearch = true;
    /// Enter in the search field activates the current (or first) row.
    bool activateOnEnterInSearch = true;
    /// Enter in the list activates the current row.
    bool activateOnEnterInList = true;
    /// A pending debounced search is flushed before activation.
    bool flushSearchBeforeActivate = true;
    /// Printable characters typed in the list are appended to the search.
    bool typeToSearch = true;
    bool tabFromSearchToList = true;
    bool tabFromListToSearch = true;
    /// Focusing the list selects its first row when nothing is current.
    bool selectFirstRowWhenFocusingList = false;
    /// Shift+Up/Down extends the selection from the row navigation started at.
    bool extendSelectionWithShift = true;
  };

  SearchListController(QLineEdit *search, QAbstractItemView *view,
                       QObject *parent = nullptr);

  void setOptions(const Options &options);
  Options options() const { return m_options; }

  /// Registers another search field driving the same list. Tab-per-source
  /// dialogs share one result list, so typed characters go to the last-focused
  /// field.
  void addSearchSource(QLineEdit *search);

  /// The search field keys and forwarded characters currently go to.
  QLineEdit *activeSearch() const;

  /// The current row, or the first visible row when none is current.
  QModelIndex currentOrFirstIndex() const;

  /// First visible (not filtered-out) row of the list, or an invalid index.
  QModelIndex firstVisibleIndex() const;

  void focusList();
  void focusSearch();

signals:
  /// Enter from either side, with the row the user was looking at.
  void activated(const QModelIndex &index);
  /// Emitted when a pending debounced filter was applied before activation.
  void searchFlushed();
  /// Emitted when focus moved back to the search field (Up/Tab from the
  /// list), for callers that place the caret themselves.
  void searchFocused();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  bool isViewObject(QObject *watched) const;
  QLineEdit *searchSource(QObject *watched) const;
  int rowCount() const;
  bool isRowHidden(int row) const;
  int nextVisibleRow(int fromRow, int step) const;
  void moveSelection(int step, bool extendSelection);
  void selectRow(int row, bool extendSelection);
  void flushPendingSearch();

  QPointer<QLineEdit> m_search;
  QPointer<QLineEdit> m_activeSearch;
  QVector<QPointer<QLineEdit>> m_searchSources;
  QPointer<QAbstractItemView> m_view;
  Options m_options;
  int m_anchorRow = -1;
};

}