#pragma once

#include <QMenu>

class QKeyEvent;
class QMouseEvent;

namespace CommonUi {

/// A QMenu whose checkable entries toggle in place without closing the menu.
///
/// Qt hides a menu as soon as one of its actions is activated. For a generated
/// list of checkable entries (add/remove a track from several playlists, toggle
/// several columns, ...) that forces the user to reopen the menu for every
/// toggle. PersistentMenu swallows the activation of enabled, checkable leaf
/// entries and triggers them itself, so the menu stays open. Every other entry
/// -- and a click outside the menu -- closes it exactly as before.
class PersistentMenu : public QMenu {
  Q_OBJECT
public:
  explicit PersistentMenu(QWidget *parent = nullptr);
  explicit PersistentMenu(const QString &title, QWidget *parent = nullptr);
  ~PersistentMenu() override = default;

  /// Adds a checkable entry that keeps the menu open when toggled.
  QAction *addCheckableAction(const QString &text, bool checked = false);

  /// Adds a checkable entry plus a handler receiving the new checked state.
  template <typename Functor>
  QAction *addCheckableAction(const QString &text, bool checked, Functor &&handler);

protected:
  void mouseReleaseEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  /// An enabled, checkable leaf entry: activating it must toggle in place.
  static bool isToggleAction(const QAction *action);
};

template <typename Functor>
QAction *PersistentMenu::addCheckableAction(const QString &text, bool checked,
                                            Functor &&handler) {
  QAction *action = addCheckableAction(text, checked);
  connect(action, &QAction::triggered, this,
          [handler = std::forward<Functor>(handler)](bool state) mutable {
            handler(state);
          });
  return action;
}

}