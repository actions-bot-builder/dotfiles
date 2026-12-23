#pragma once

#include <QDialog>
#include <QPointer>
#include <QVector>

class QLabel;
class QTimer;
class QTreeWidget;
class QWidget;

/// One row of the runtime snapshot: a section header (`name` empty) or a
/// `name`/`value` pair inside `section`.
struct WidgetPropertyRow {
  QString section;
  QString name;
  QString value;
};

/// Returns a widget's current runtime state, readable and dynamic properties,
/// and the application's Qt environment.
QVector<WidgetPropertyRow> widgetRuntimeProperties(QWidget *widget);

/// A non-modal, periodically refreshed view of one widget's runtime properties.
class WidgetPropertiesDialog : public QDialog {
  Q_OBJECT
public:
  static QString dialogObjectName();
  static QString treeObjectName();
  /// Refresh interval used while the popup is visible.
  static int refreshIntervalMs();

  explicit WidgetPropertiesDialog(QWidget *inspected, QWidget *parent = nullptr);
  ~WidgetPropertiesDialog() override;

  QWidget *inspectedWidget() const { return m_inspected; }

  /// Replaces the widget being inspected without recreating the popup.
  void setInspectedWidget(QWidget *widget);

  /// Re-reads every value into the tree. Called by the refresh timer, and
  /// exposed so a test or caller can force an immediate update.
  void refreshValues();

  /// Shows the popup beside `globalPosition`, clamped to the screen.
  void showAt(const QPoint &globalPosition);

  QTreeWidget *tree() const { return m_tree; }

private:
  void setupUi();
  void updateTitle();

  QPointer<QWidget> m_inspected;
  QLabel *m_subtitle = nullptr;
  QTreeWidget *m_tree = nullptr;
  QTimer *m_refreshTimer = nullptr;
};
