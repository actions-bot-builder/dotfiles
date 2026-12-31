#pragma once

#include <QStringList>
#include <QWidget>
#include <QtGlobal>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QScrollArea;
class QVBoxLayout;

namespace CommonUi {

class GripSplitter;
class Panel;

/// Editor for a list of directory paths.
class PathListEditor : public QWidget {
  Q_OBJECT
public:
  enum class DisplayMode { Rows, List };

  explicit PathListEditor(QWidget *parent = nullptr);
  PathListEditor(const QString &title, const QString &hint, QWidget *parent = nullptr);

  void setTitle(const QString &title);
  void setHint(const QString &hint);
  void setPlaceholderText(const QString &placeholder);
  void setBrowseDialogTitle(const QString &title);

  /// Switches presentation, keeping the current paths.
  void setDisplayMode(DisplayMode mode);
  DisplayMode displayMode() const { return m_mode; }

  /// Fixed height of the rows/list viewport; <= 0 lets it expand with the
  /// parent layout.
  void setViewHeight(int height);

  /// Grow or shrink the containing window with the list pane during splitter
  /// drags. Disabled by default. Stack editors that use this as panes of one
  /// GripSplitter (SettingsDialogBase::addFieldSplitter) rather than directly in
  /// a tab layout: a grown pane's minimum height then exceeded the slot the
  /// layout gave it, and the pane painted over the field below.
  void setResizeWindowWithView(bool enabled);
  bool resizeWindowWithView() const { return m_resizeWindowWithView; }

  /// The add-row input, e.g. to set an object name for tests.
  QLineEdit *input() const { return m_input; }

  /// Trimmed, non-empty entries in display order. Duplicates from manual row
  /// edits are preserved; callers that need uniqueness dedupe on save.
  QStringList paths() const;
  /// Replaces all entries without emitting pathsChanged(). Resets the undo
  /// history, so a consumer loading its saved value starts from a clean slate.
  void setPaths(const QStringList &paths);

  bool canUndo() const;
  bool canRedo() const;

public slots:
  /// Trims and appends `path`; empty paths and exact duplicates are ignored.
  void addPath(const QString &path);

  /// Built-in history of every add/remove/row edit; Ctrl+Z and Ctrl+Shift+Z
  /// (or Ctrl+Y) are installed on the editor, so consumers get undo for free.
  void undo();
  void redo();

signals:
  void pathsChanged(const QStringList &paths);

protected:
  /// A row editor accepts QLineEdit's own undo shortcut, which keeps the
  /// editor-level QShortcut from firing; the history handles it instead.
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct Row {
    QWidget *widget = nullptr;
    QLineEdit *edit = nullptr;
    bool operator==(const Row &other) const = default;
  };

  void initUi(const QString &title, const QString &hint);
  void rebuildView();
  void resetHistory();
  void recordHistory();
  void applyHistoryState(const QStringList &paths);
  void appendRow(const QString &path);
  void appendItem(const QString &path);
  void removeRowFor(QLineEdit *edit);
  void removeRow(Row row);
  void removeCurrentItem();
  void updateRowValidation(QLineEdit *edit);
  void updateItemValidation(QListWidgetItem *item);
  void onAddClicked();
  void onBrowseClicked();

  DisplayMode m_mode = DisplayMode::Rows;
  QString m_browseDialogTitle = QStringLiteral("Select Folder");

  QLabel *m_titleLabel = nullptr;
  QLabel *m_hintLabel = nullptr;
  QWidget *m_listContainer = nullptr;
  Panel *m_rowsPanel = nullptr;
  Panel *m_listPanel = nullptr;
  QScrollArea *m_scroll = nullptr;
  QWidget *m_rowsContainer = nullptr;
  QVBoxLayout *m_rowsLayout = nullptr;
  QListWidget *m_list = nullptr;
  GripSplitter *m_splitter = nullptr;
  QList<Row> m_rows;

  QLineEdit *m_input = nullptr;
  QPushButton *m_removeBtn = nullptr;

  QList<QStringList> m_history;
  int m_historyIndex = -1;
  bool m_restoring = false;
  quint64 m_historyApplySequence = 0;
  bool m_resizeWindowWithView = false;
  bool m_splitterDragging = false;
  int m_dragStartGlobalY = 0;
  int m_dragStartListHeight = 0;
  int m_dragStartAddRowHeight = 0;
  int m_dragStartEditorHeight = 0;
  int m_dragStartWindowHeight = 0;
  int m_dragStartWindowMinimumHeight = 0;
};

}
