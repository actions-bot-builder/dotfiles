#include "common-qt/navigation_history.h"

#include <common-qt/widgets.h>

namespace CommonUi::NavigationDetail {

namespace {

/// Application-wide filter that only consumes back/forward mouse buttons
/// pressed inside one target widget. Watching the application rather than the
/// widget itself covers child widgets created after installation (a list's
/// viewport, a popup button); the ancestor check keeps unrelated windows out.
class BackForwardFilter : public QObject {
public:
  BackForwardFilter(QWidget *target, std::function<void(bool forward)> navigate)
      : QObject(target), m_target(target), m_navigate(std::move(navigate)) {}

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (!m_target) {
      return false;
    }
    const QEvent::Type type = event->type();
    if (type != QEvent::MouseButtonPress && type != QEvent::MouseButtonRelease) {
      return false;
    }

    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() != Qt::BackButton && mouse->button() != Qt::ForwardButton) {
      return false;
    }

    const auto *widget = qobject_cast<QWidget *>(watched);
    if (!widget || !(widget == m_target || m_target->isAncestorOf(widget))) {
      return false;
    }

    if (type == QEvent::MouseButtonPress && m_navigate) {
      m_navigate(mouse->button() == Qt::ForwardButton);
    }
    return true;
  }

private:
  QPointer<QWidget> m_target;
  std::function<void(bool forward)> m_navigate;
};

}
void installBackForwardFilter(QWidget *target, std::function<void(bool forward)> navigate) {
  if (!target || !qApp) {
    return;
  }
  auto *filter = new BackForwardFilter(target, std::move(navigate));
  qApp->installEventFilter(filter);
  // The filter is parented to the target, but qApp holds a raw pointer to it:
  // clear that registration when the target dies.
  QObject::connect(target, &QObject::destroyed, qApp,
                   [filter]() { qApp->removeEventFilter(filter); });
}

}