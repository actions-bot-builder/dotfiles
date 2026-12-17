#pragma once

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

class QJsonObject;
class QPoint;
class QTableView;

namespace CommonUi {

/// Remembers a table's column layout per machine.
class ColumnPersistence : public QObject {
  Q_OBJECT
public:
  /// Flex column index: rightmost visible column (regardless of hidden/moved).
  static constexpr int LastVisibleColumn = -2;

  ColumnPersistence(QTableView *view, const QString &appName, const QString &tableKey,
                    QObject *parent = nullptr);
  ~ColumnPersistence() override;

  QTableView *view() const { return m_view; }
  QString appName() const { return m_appName; }
  QString tableKey() const { return m_tableKey; }

  /// Column that fills leftover width; -1 disables.
  void setFlexColumn(int column);
  int flexColumn() const { return m_flexColumn; }

  /// Column label shown in menus, falling back to headerData(DisplayRole),
  /// headerData(AccessibleTextRole), headerData(ToolTipRole), then "Column N".
  QString columnLabel(int column) const;
  void setColumnLabel(int column, const QString &label);
  void setColumnLabels(const QHash<int, QString> &labels);

  /// Widths for first run or when column count changes. Out-of-range entries ignored.
  void setDefaultWidths(const QHash<int, int> &widths);

  /// Widths that always override stored layout (e.g. icon columns).
  void setFixedWidths(const QHash<int, int> &widths);

  /// Minimum flex column width (on top of header minimum). Defaults to 60.
  void setMinimumFlexWidth(int width);

  /// Right-click header menu with checkable column entries.
  void setHeaderMenuEnabled(bool enabled);
  bool headerMenuEnabled() const { return m_headerMenuEnabled; }

  bool isColumnVisible(int column) const;
  /// Shows/hides column and stores change; last visible column never hidden.
  void setColumnVisible(int column, bool visible);

  /// True if restore() applied stored layout (not defaults).
  bool restoredFromState() const { return m_restoredFromState; }

  /// Re-runs flex column arithmetic (e.g. after layout).
  void refreshFlexColumn();

  void setSaveDelayMs(int msec);
  int saveDelayMs() const { return m_saveDelayMs; }

  /// Applies stored layout (or defaults) to view.
  void restore();

  /// Writes current layout immediately; stops pending debounce.
  void save();

  /// Drops stored layout; next restore() uses defaults.
  void clearState();

signals:
  /// Emitted after restore, visibility toggle, or reset.
  void columnsChanged();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct HeaderState {
    int columnCount = 0;
    QVector<int> order;
    QVector<int> widths;
    QVector<bool> hidden;

    bool operator==(const HeaderState &other) const = default;
  };

  void installHeaderMenu();
  void showHeaderMenu(const QPoint &position);
  void applyDefaults();
  void applyFixedWidths();
  void scheduleSave();
  void updateFlexColumn();
  int flexTargetColumn() const;
  int visibleColumnCount() const;
  QString statePath() const;
  HeaderState captureState() const;
  bool statesMatchIgnoringFlex(const HeaderState &lhs, const HeaderState &rhs) const;
  bool restoreFromDeterministicJson(const QJsonObject &stored, int columnCount);
  void captureHiddenWidthsFromHeader();

  QTableView *m_view = nullptr;
  QString m_appName;
  QString m_tableKey;
  int m_flexColumn = -1;
  int m_minimumFlexWidth = 60;
  int m_saveDelayMs = 400;
  bool m_headerMenuEnabled = true;
  bool m_restoredFromState = false;
  bool m_restoring = false;
  bool m_hasSavedState = false;
  bool m_dirty = false;
  QHash<int, int> m_defaultWidths;
  QHash<int, int> m_fixedWidths;
  QHash<int, int> m_knownWidths;
  QHash<int, QString> m_columnLabels;
  HeaderState m_savedState;
  QTimer m_saveTimer;
};

}