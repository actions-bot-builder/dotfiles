#include <common-qt/deletable_item_controller.h>

#include <common-qt/confirm_button.h>
#include <common-qt/undo_toast.h>

#include <QLayout>
#include <QMetaObject>
#include <QThread>

namespace CommonUi {

DeletableItemController::DeletableItemController(MutationFn deleteFn, MutationFn restoreFn,
                                                 TitleFn titleFn, QWidget *toastParent,
                                                 QLayout *toastLayout,
                                                 DeleteConfirmOptions options, QObject *parent)
    : QObject(parent), m_deleteFn(std::move(deleteFn)), m_restoreFn(std::move(restoreFn)),
      m_titleFn(std::move(titleFn)), m_toastParent(toastParent), m_toastLayout(toastLayout),
      m_options(std::move(options)) {}

void DeletableItemController::showToast(const QString &id) {
  if (!m_toastParent) {
    return;
  }
  const QString title = m_titleFn ? m_titleFn(id) : id;
  auto *toast = new UndoToast(title, m_toastParent);
  connect(toast, &UndoToast::undoRequested, this, [this, id]() { requestRestore(id); });
  connect(toast, &UndoToast::dismissed, this, [this, id](UndoToast *) {
    auto it = m_pending.find(id);
    if (it != m_pending.end()) {
      it->toast = nullptr;
    }
  });
  if (m_toastLayout) {
    m_toastLayout->addWidget(toast);
  }
  m_pending[id].toast = toast;
}

void DeletableItemController::bindConfirmButton(ConfirmButton *button, const QString &id) {
  if (!button) {
    return;
  }
  button->setConfirmText(m_options.confirmText);
  button->setConfirmTimeoutMs(m_options.confirmTimeoutMs);
  button->setContext(id);

  // One connection per button, not one per selection change: the id travels
  // through confirmedWithContext(), so rebinding only needs setContext(). The
  // set is per controller and tracks destruction, so a button can be bound
  // again by a later controller.
  if (!m_boundButtons.contains(button)) {
    m_boundButtons.insert(button);
    connect(button, &ConfirmButton::confirmedWithContext, this,
            [this](const QString &context) {
              if (!context.isEmpty()) {
                requestDelete(context);
              }
            });
    connect(button, &QObject::destroyed, this,
            [this, button]() { m_boundButtons.remove(button); });
  }
}

void DeletableItemController::requestDelete(const QString &id) {
  if (id.isEmpty() || m_pending.contains(id) || !m_deleteFn) {
    return;
  }
  m_pending.insert(id, Pending{});
  showToast(id);

  const QPointer<DeletableItemController> self(this);
  m_deleteFn(id, [self, id](MutationStatus status) {
    if (!self) {
      return;
    }
    const auto apply = [self, id, status]() {
      if (!self) {
        return;
      }
      auto it = self->m_pending.find(id);
      if (it == self->m_pending.end()) {
        return; // forgotten while the mutation was in flight.
      }
      it->deleteFinished = true;
      const bool restoreQueued = it->restoreRequested;
      emit self->deleteFinished(id, status);
      if (restoreQueued) {
        self->runRestore(id);
      }
    };
    if (self->thread() == QThread::currentThread()) {
      apply();
    } else {
      QMetaObject::invokeMethod(self, apply, Qt::QueuedConnection);
    }
  });
}

void DeletableItemController::requestRestore(const QString &id) {
  if (id.isEmpty()) {
    return;
  }
  emit restoreRequested(id);
  auto it = m_pending.find(id);
  if (it == m_pending.end()) {
    // Nothing pending: still let the store restore it (a row may have been
    // removed by a refresh rather than by this controller).
    runRestore(id);
    return;
  }
  if (!it->deleteFinished) {
    it->restoreRequested = true;
    return;
  }
  runRestore(id);
}

void DeletableItemController::runRestore(const QString &id) {
  if (!m_restoreFn) {
    dropPending(id);
    return;
  }
  const QPointer<DeletableItemController> self(this);
  m_restoreFn(id, [self, id](MutationStatus status) {
    if (!self) {
      return;
    }
    const auto apply = [self, id, status]() {
      if (!self) {
        return;
      }
      self->dropPending(id);
      emit self->restoreFinished(id, status);
    };
    if (self->thread() == QThread::currentThread()) {
      apply();
    } else {
      QMetaObject::invokeMethod(self, apply, Qt::QueuedConnection);
    }
  });
}

void DeletableItemController::dropPending(const QString &id) {
  auto it = m_pending.find(id);
  if (it == m_pending.end()) {
    return;
  }
  if (it->toast) {
    it->toast->deleteLater();
  }
  m_pending.erase(it);
}

void DeletableItemController::forget(const QString &id) {
  auto it = m_pending.find(id);
  if (it == m_pending.end()) {
    return;
  }
  if (it->toast) {
    it->toast->deleteLater();
  }
  m_pending.erase(it);
}

}
