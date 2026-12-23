#pragma once

#include <QKeySequence>
#include <QObject>
#include <QString>
#include <QVector>

#include <functional>

class QAbstractButton;
class QShortcut;
class QWidget;

namespace CommonUi {

class ShortcutHelpDialog;

/// Registers a window's keyboard shortcuts in one place.
///
/// Adding the same key again replaces the previous shortcut, so an app can
/// re-register on a configuration change without leaking QShortcut objects.
/// helpText() produces a ready-to-show cheat sheet from the same registrations.
class ShortcutMap : public QObject {
  Q_OBJECT
public:
  explicit ShortcutMap(QWidget *parent);

  void add(const QKeySequence &key, std::function<void()> fn,
           const QString &description = QString());

  /// Window-scoped shortcut that toggles a checkable button, or clicks a
  /// non-checkable one.
  void add(const QKeySequence &key, QAbstractButton *toggleTarget,
           const QString &description = QString());

  bool contains(const QKeySequence &key) const;
  void remove(const QKeySequence &key);
  void clear();

  /// "Ctrl+F — Focus search\nCtrl+1 — Show library" for a help overlay.
  QString helpText() const;

  /// Registered key/description pairs, in registration order.
  const QVector<QPair<QKeySequence, QString>> &entries() const { return m_descriptions; }

  /// Native label for a key ("Ctrl+F"), for hints that must match the
  /// registered shortcut instead of spelling it out again.
  static QString keyLabel(const QKeySequence &key);

  /// Opens a non-modal cheat sheet built from entries() and returns it, so the
  /// caller can keep or delete it. An empty title uses "Keyboard Shortcuts".
  ShortcutHelpDialog *showHelpDialog(QWidget *parent = nullptr,
                                     const QString &title = QString());

private:
  QString keyId(const QKeySequence &key) const;

  QWidget *m_parent = nullptr;
  QVector<QShortcut *> m_shortcuts;
  QVector<QPair<QKeySequence, QString>> m_descriptions;
};

}