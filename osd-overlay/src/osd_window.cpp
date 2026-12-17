#include "osd_window.h"
#include <common-qt/widgets.h>

#include <QWindow>

OsdWindow::OsdWindow(QScreen *screen,
                     LayerShellQt::Window::Anchors anchors,
                     const QSize &size,
                     QWidget *parent)
    : QWidget(parent)
{
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus
                   | Qt::WindowTransparentForInput);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_NoSystemBackground);
    resize(size);

    // LayerShellQt must be attached after the native window exists but before it is shown.
    // Showing first would create a regular xdg_toplevel shell surface instead.
    createWinId();
    if (auto *layer = LayerShellQt::Window::get(windowHandle())) {
        layer->setLayer(LayerShellQt::Window::LayerOverlay);
        layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
        layer->setExclusiveZone(0);
        layer->setScope(QStringLiteral("osd-overlay"));
        layer->setActivateOnShow(false);
        layer->setAnchors(anchors);
        if (screen) {
            layer->setScreen(screen);
        }
    } else {
        qWarning("osd-overlay: LayerShellQt is not available; falling back to a normal window");
    }

    animation_ = new QPropertyAnimation(this, "contentOpacity", this);
    animation_->setEasingCurve(QEasingCurve::Linear);
}

qreal OsdWindow::contentOpacity() const
{
    return opacity_;
}

void OsdWindow::setContentOpacity(qreal opacity)
{
    opacity_ = qBound(0.0, opacity, 1.0);
    update();
}

void OsdWindow::fadeTo(qreal target, int durationMs)
{
    animation_->stop();
    if (durationMs <= 0) {
        setContentOpacity(target);
        return;
    }

    animation_->setStartValue(opacity_);
    animation_->setEndValue(qBound(0.0, target, 1.0));
    animation_->setDuration(durationMs);
    animation_->start();
}

void OsdWindow::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    paintContent(painter);
}
