#pragma once

#include <QHash>
#include <QMetaType>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>

class QLayout;
class QWidget;

namespace CommonUi {

/// Result of a delete or restore, in terms the caller can act on:
///   Applied        — the server accepted the change.
///   DeferredOffline — unreachable; the change stayed in the local cache.
///   Rejected       — the server refused; the local cache and the server disagree.
enum class MutationStatus { Applied, DeferredOffline, Rejected };

class ConfirmButton;
class UndoToast;

struct DeleteConfirmOptions {
  int confirmTimeoutMs = 4000;
  QString confirmText = QStringLiteral("Confirm deletion");
  bool requireDoubleClick = true;
  int undoTimeoutMs = 5000;
};

/// Controller for deleting and restoring items.
class DeletableItemController : public QObject {
  Q_OBJECT
public:
  /// `done(status)` reports whether the server applied the change, kept it
  /// locally because it was unreachable, or refused it.
  using MutationFn =
      std::function<void(const QString &id, std::function<void(MutationStatus)> done)>;

  using TitleFn = std::function<QString(const QString &id)>;

  DeletableItemController(MutationFn deleteFn, MutationFn restoreFn, TitleFn titleFn,
                          QWidget *toastParent, QLayout *toastLayout = nullptr,
                          DeleteConfirmOptions options = {}, QObject *parent = nullptr);

  /// Starts a delete unless one is already pending for `id`.
  void requestDelete(const QString &id);
  /// Restores, or queues the restore behind an in-flight delete.
  void requestRestore(const QString &id);
  /// True while a delete is pending and has not reported back yet.
  bool isDeleteInFlight(const QString &id) const {
    const auto it = m_pending.constFind(id);
    return it != m_pending.constEnd() && !it->deleteFinished;
  }

  /// Two-step Delete button: the second click calls requestDelete(id).
  void bindConfirmButton(ConfirmButton *button, const QString &id);

  /// Drops the pending entry and its toast without calling either mutation.
  void forget(const QString &id);
  bool isPending(const QString &id) const { return m_pending.contains(id); }

signals:
  /// Emitted as soon as a restore is asked for, including one that has to wait
  /// for an in-flight delete, so the caller can show the row as active again
  /// before the server answers.
  void restoreRequested(const QString &id);
  void deleteFinished(const QString &id, MutationStatus status);
  void restoreFinished(const QString &id, MutationStatus status);

private:
  struct Pending {
    bool deleteFinished = false;
    bool restoreRequested = false;
    QPointer<UndoToast> toast;
  };

  void showToast(const QString &id);
  void dropPending(const QString &id);
  void runRestore(const QString &id);

  MutationFn m_deleteFn;
  MutationFn m_restoreFn;
  TitleFn m_titleFn;
  QPointer<QWidget> m_toastParent;
  QPointer<QLayout> m_toastLayout;
  DeleteConfirmOptions m_options;
  QHash<QString, Pending> m_pending;
  QSet<QObject *> m_boundButtons;
};

}
Q_DECLARE_METATYPE(CommonUi::MutationStatus)
