#pragma once

#include <QTabBar>
#include <QTabWidget>

class QKeyEvent;
class QStyleOptionTab;
class QToolButton;

namespace CommonUi {

/// Pane tabs join their page without a selected-tab accent stripe. The bar also
/// supports optional close buttons inset from each tab's edge and a new-tab
/// button beside the last tab.

class TabBar : public QTabBar {
  Q_OBJECT
public:
  explicit TabBar(QWidget *parent = nullptr);

  bool closeButtonsVisible() const { return m_closeButtonsVisible; }
  /// Puts a close button on the right side of every tab, including tabs added
  /// later; clicking one emits tabCloseRequested(index).
  void setCloseButtonsVisible(bool visible);

  bool addTabButtonVisible() const;
  /// Shows the "+" button right after the last tab.
  void setAddTabButtonVisible(bool visible);

  /// Rect of the "+" button, in this widget's coordinates; null when hidden.
  QRect addTabButtonRect() const;

  QToolButton *addButton() const { return m_addButton; }

signals:
  void addTabRequested();

protected:
  QSize tabSizeHint(int index) const override;
  QSize minimumTabSizeHint(int index) const override;
  void initStyleOption(QStyleOptionTab *option, int index) const override;
  // Draws the selected tab's border down to the pane frame, so the two read as
  // one outline instead of stopping at the tab's bottom edge.
  void paintEvent(QPaintEvent *event) override;
  // The "+" follows the last tab, so its position changes without the bar being
  // resized; the tabs have to be relaid out when they change.
  void tabInserted(int index) override;
  void tabRemoved(int index) override;
  void tabLayoutChange() override;
  void resizeEvent(QResizeEvent *event) override;

private:
  void attachCloseButton(int index);
  void detachCloseButton(int index);
  int indexOfCloseButton(const QWidget *button) const;
  void layoutAddButton();

  QToolButton *m_addButton = nullptr;
  bool m_closeButtonsVisible = false;
};

class TabWidget : public QTabWidget {
  Q_OBJECT
  Q_PROPERTY(bool paneBorderVisible READ paneBorderVisible WRITE setPaneBorderVisible)

public:
  explicit TabWidget(QWidget *parent = nullptr);

  /// Replaces the bar. QTabWidget keeps this protected; an app whose tabs need
  /// affordances the default bar cannot express installs its own QTabBar
  /// subclass here. The tab widget takes ownership of `tabBar`.
  using QTabWidget::setTabBar;

  TabBar *tabBar() const;

  void setDocumentMode(bool enabled);

  bool closeButtonsVisible() const { return m_closeButtonsVisible; }
  void setCloseButtonsVisible(bool visible);

  bool addTabButtonVisible() const { return m_addTabButtonVisible; }
  void setAddTabButtonVisible(bool visible);

  /// Rect of the "+" button in the tab widget's coordinates; null when the
  /// button is hidden.
  QRect newTabButtonRect() const;

  bool paneBorderVisible() const { return m_paneBorderVisible; }
  void setPaneBorderVisible(bool visible);

  /// Insets pages and corner widgets from the same left and right edges
  /// when the tabs are on top or bottom. Pass zero for the default layout.
  void setPaneHorizontalInset(int inset);

signals:
  void addTabRequested();

protected:
  void paintEvent(QPaintEvent *event) override;
  /// Keeps the tab bar's Left/Right switching now that the bar itself is out
  /// of the focus chain (it would otherwise paint a focused-tab underline).
  void keyPressEvent(QKeyEvent *event) override;

private:
  bool m_paneBorderVisible = true;
  bool m_closeButtonsVisible = false;
  bool m_addTabButtonVisible = false;
};

}
