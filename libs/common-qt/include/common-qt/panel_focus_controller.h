#pragma once

#include <QList>
#include <QObject>

class QAbstractItemView;
class QKeyEvent;
class QLineEdit;
class QWidget;

namespace CommonUi {

/// Keyboard focus controller for search and list panels.
class PanelFocusController : public QObject {
  Q_OBJECT
public:
  explicit PanelFocusController(QObject *parent = nullptr);

  /// The field that receives typing. Registered as the first stop of the ring.
  void addSearchSource(QLineEdit *source);

  /// Appends a panel to the ring. With `activateOnEnter` the controller
  /// consumes Enter and emits panelActivated() instead of letting the view
  /// handle it.
  void addPanel(QAbstractItemView *view, bool activateOnEnter = true);

  /// Field that type-in-panel is redirected to; defaults to the search source.
  void setTypeTarget(QLineEdit *target);
  QLineEdit *typeTarget() const;

  void setTabCyclesPanels(bool enabled);
  void setDownEntersFirstPanel(bool enabled);

  QAbstractItemView *focusedPanel() const;

signals:
  /// Enter in the search field. The caller flushes its pending filter.
  void searchSubmitted();
  /// Enter in a panel registered with activateOnEnter.
  void panelActivated(QAbstractItemView *view);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  struct Panel {
    QAbstractItemView *view = nullptr;
    bool activateOnEnter = true;
  };

  bool handleKey(QWidget *focused, QKeyEvent *event);
  bool focusNext(int delta);
  bool focusPanel(int index);
  int panelIndexOf(QWidget *widget) const;
  bool isSearchWidget(QWidget *widget) const;
  QWidget *focusTargetFor(const Panel &panel) const;
  void selectCurrentOrFirst(const Panel &panel) const;

  QLineEdit *m_search = nullptr;
  QLineEdit *m_typeTarget = nullptr;
  QList<Panel> m_panels;
  bool m_tabCyclesPanels = true;
  bool m_downEntersFirstPanel = true;
};

}