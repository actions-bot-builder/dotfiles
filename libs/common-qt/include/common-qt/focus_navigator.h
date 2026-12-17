#pragma once

#include <QObject>
#include <QPointer>
#include <QVector>

class QAbstractItemView;
class QLineEdit;
class QWidget;

namespace CommonUi {

/// Keyboard focus order across an arbitrary set of widgets (search field,
/// filter checkboxes, one or more lists).
///
/// For "search field + the list it filters" prefer SearchListController, which
/// adds row navigation, activation and typing redirection. Use this only when
/// several unrelated widgets share the tab order.
class FocusNavigator : public QObject {
public:
  struct Options {
    bool searchTabToList = true;
    bool listTabToSearch = true;
    bool searchDownToList = true;
    bool listUpToSearch = true;
    bool typeToSearch = true;
    bool selectFirstRowWhenFocusing = false;
  };

  FocusNavigator(QLineEdit *search, QAbstractItemView *view,
                 QObject *parent = nullptr);

  void setOptions(const Options &options);
  void addFocusSource(QWidget *source);
  QWidget *lastFocusSource() const;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  bool isViewObject(QObject *object) const;
  QWidget *focusSource(QObject *object) const;
  void focusList(QWidget *source);

  QPointer<QLineEdit> m_search;
  QPointer<QAbstractItemView> m_view;
  QVector<QPointer<QWidget>> m_focusSources;
  QPointer<QWidget> m_lastFocusSource;
  Options m_options;
};

}