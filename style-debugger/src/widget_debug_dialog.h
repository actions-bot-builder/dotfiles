#pragma once

#include <QColor>
#include <QDialog>
#include <QPointer>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;
class WidgetPropertiesDialog;

/// Lists live widgets and outlines the selected widget with a mouse-transparent
/// overlay, without changing the inspected layout or selection.
class WidgetDebugDialog : public QDialog {
  Q_OBJECT
public:
  /// The outline colour shared by the overlay and the debug tree.
  static QColor highlightColor();
  /// Object name of the overlay child, so a widget can be checked for it.
  static QString overlayObjectName();

  explicit WidgetDebugDialog(QWidget *parent = nullptr);
  ~WidgetDebugDialog() override;

  /// The widget currently outlined, or nullptr.
  QWidget *highlightedWidget() const { return m_highlighted; }

  /// Outlines `widget`; nullptr clears the outline. The dialog's own widgets
  /// and anything inside the dialog are ignored.
  void highlight(QWidget *widget);

  /// Rebuilds the tree from the widgets that exist now.
  void refresh();

  /// Hides every row that neither matches `text` (object name, class or text)
  /// nor has a matching child. An empty filter shows everything.
  void applyFilter(const QString &text);

  /// True while the component picker is armed: the next click on a widget
  /// outside this dialog selects (and outlines) that widget.
  bool isPicking() const { return m_picking; }

  /// Arms or disarms the component picker. Arming shows a crosshair cursor and
  /// installs the application-wide click catcher; Escape or a click on any
  /// widget disarms it.
  void setPicking(bool picking);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void setupUi();
  void clearOverlay();
  bool filterItem(QTreeWidgetItem *item, const QString &needle);

  QTreeWidgetItem *itemForWidget(QWidget *widget) const;
  void pickWidget(QWidget *widget);
  void showRuntimeValues(QTreeWidgetItem *item);

  QLabel *m_hint = nullptr;
  QLineEdit *m_filter = nullptr;
  QTreeWidget *m_tree = nullptr;
  QPushButton *m_pickButton = nullptr;
  QPointer<QWidget> m_highlighted;
  QPointer<QWidget> m_overlay;
  QPointer<WidgetPropertiesDialog> m_properties;
  bool m_picking = false;
};
