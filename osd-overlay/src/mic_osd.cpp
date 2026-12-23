#include "mic_osd.h"
#include <common-qt/widgets.h>


namespace {
constexpr int kWindowSize = 180;
constexpr int kIconSize = 110;
constexpr qreal kBorderWidth = 2.0;
constexpr qreal kCornerRadius = 24.0;
constexpr qreal kTargetOpacity = 0.40;
const QColor kNeonRed(255, 51, 51);
constexpr int kFadeDurationMs = 128; // 8 steps of 0.05 every 16 ms, like the GTK version.
} // namespace

MicOsd::MicOsd(QScreen *screen, QWidget *parent)
    : OsdWindow(screen, LayerShellQt::Window::Anchors(), QSize(kWindowSize, kWindowSize), parent)
{
    setFixedSize(kWindowSize, kWindowSize);
    cacheIcon();
}

bool MicOsd::isMuted() const
{
    return muted_;
}

void MicOsd::setMuted(bool muted, bool force)
{
    if (!force && muted_ == muted) {
        return;
    }
    muted_ = muted;
    fadeTo(muted ? kTargetOpacity : 0.0, kFadeDurationMs);
}

void MicOsd::cacheIcon()
{
    // Standalone app (no common-qt link): keep the local theme lookup.
    QIcon icon = QIcon::fromTheme(QStringLiteral("microphone-sensitivity-muted-symbolic"));
    if (icon.isNull()) {
        icon = QIcon::fromTheme(QStringLiteral("audio-input-microphone-muted-symbolic"));
    }
    if (icon.isNull()) {
        return;
    }

    // Tint once, at startup. Doing it per repaint would allocate two raster surfaces and a
    // QPainter inside the animation that fades the square in, and the icon never changes.
    const qreal dpr = devicePixelRatioF();
    QPixmap base = icon.pixmap(QSize(kIconSize, kIconSize), dpr, QIcon::Normal, QIcon::Off);
    if (base.isNull()) {
        return;
    }
    base.setDevicePixelRatio(1.0);

    QPixmap tinted(base.size());
    tinted.fill(Qt::transparent);
    {
        QPainter tintPainter(&tinted);
        tintPainter.drawPixmap(0, 0, base);
        tintPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tintPainter.fillRect(tinted.rect(), kNeonRed);
    }
    tinted.setDevicePixelRatio(dpr);

    iconSize_ = QSize(kIconSize, kIconSize);
    icon_ = tinted;
}

void MicOsd::paintContent(QPainter &painter)
{
    const qreal alpha = contentOpacity();
    if (alpha <= 0.001) {
        return;
    }

    const QRectF frame = QRectF(rect()).adjusted(kBorderWidth / 2.0,
                                                 kBorderWidth / 2.0,
                                                 -kBorderWidth / 2.0,
                                                 -kBorderWidth / 2.0);
    QPainterPath outline;
    outline.addRoundedRect(frame, kCornerRadius, kCornerRadius);
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(kNeonRed.red(), kNeonRed.green(), kNeonRed.blue(),
                               qRound(255 * alpha)),
                        kBorderWidth));
    painter.drawPath(outline);

    if (icon_.isNull()) {
        return;
    }

    painter.setOpacity(alpha);
    painter.drawPixmap(QPointF((width() - iconSize_.width()) / 2.0,
                               (height() - iconSize_.height()) / 2.0),
                       icon_);
}
