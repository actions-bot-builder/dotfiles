#pragma once

#include <QWidget>
#include <LayerShellQt/Window>

class QPainter;
class QPropertyAnimation;
class QScreen;

/// Base for the overlay surfaces.
///
/// The window is a Wayland layer surface (via LayerShellQt), click-through, keyboard-less and
/// free of any decoration. Opacity is painted, not applied to the window, because Wayland
/// compositors do not implement `QWindow::setOpacity`.
///
/// Subclasses map the surface once and then only ever repaint it. Unmapping it with hide()
/// destroys the wl_surface, and the next show() rebuilds a plain surface without the
/// layer-shell role, which is why the GTK original could hide and show freely while this
/// port may not.
class OsdWindow : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal contentOpacity READ contentOpacity WRITE setContentOpacity)

public:
    OsdWindow(QScreen *screen,
              LayerShellQt::Window::Anchors anchors,
              const QSize &size,
              QWidget *parent = nullptr);

    qreal contentOpacity() const;
    void setContentOpacity(qreal opacity);

    void fadeTo(qreal target, int durationMs);

protected:
    void paintEvent(QPaintEvent *event) override;
    virtual void paintContent(QPainter &painter) = 0;

private:
    QPropertyAnimation *animation_ = nullptr;
    qreal opacity_ = 0.0;
};
