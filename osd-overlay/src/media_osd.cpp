#include "media_osd.h"
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainterPath>
#include <QTimer>
#include <QtMath>
#include <QUrl>

namespace {
constexpr int kBarHeight = 140;
constexpr int kArtSize = 96;
constexpr int kArtGap = 18;
constexpr qreal kArtRadius = 6.0;
constexpr int kProgressHeight = 6;
constexpr int kProgressTopMargin = 4;
constexpr int kProgressBottomMargin = 14;
constexpr int kSpacing = 2;
constexpr int kSideMargin = 24;
constexpr qreal kWindowOpacity = 1.0;
constexpr qreal kBackgroundAlpha = 0.60;
constexpr qreal kTrackAlpha = 70.0 / 255.0;
constexpr qreal kFillAlpha = 235.0 / 255.0;
constexpr int kFadeDurationMs = 300;
} // namespace

MediaOsd::MediaOsd(QScreen *screen, QWidget *parent)
    : OsdWindow(screen,
                LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop
                                              | LayerShellQt::Window::AnchorLeft
                                              | LayerShellQt::Window::AnchorRight),
                QSize(screen ? screen->geometry().width() : 1920, kBarHeight),
                parent)
{
    setFixedHeight(kBarHeight);

    hideTimer_ = new QTimer(this);
    hideTimer_->setSingleShot(true);
    connect(hideTimer_, &QTimer::timeout, this, &MediaOsd::startFade);
}

QString MediaOsd::cleanText(const QString &text)
{
    const QString trimmed = text.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("-") : trimmed;
}

void MediaOsd::updateSong(const QString &title, const QString &artist, const QString &artUrl)
{
    title_ = title;
    artist_ = artist;
    // A new track replaces the artwork, including when it has none: keeping the
    // previous cover would show the wrong album for the rest of the banner.
    setArtwork(artUrl);
    seek_ = false;
    hasProgress_ = false;
    progress_ = 0.0;
    update();
    showContent(1200);
}

void MediaOsd::updateSeek(const QString &timeText,
                          const QString &title,
                          const QString &artist,
                          bool hasProgress,
                          double progress,
                          const QString &artUrl)
{
    timeText_ = timeText;
    if (!title.isEmpty()) {
        title_ = title;
    }
    if (!artist.isEmpty()) {
        artist_ = artist;
    }
    // Seek messages repeat the current track, so an absent artwork field means
    // "unchanged" rather than "no artwork".
    if (!artUrl.isEmpty()) {
        setArtwork(artUrl);
    }
    seek_ = true;
    hasProgress_ = hasProgress;
    progress_ = qBound(0.0, progress, 1.0);
    update();
    showContent(1200);
}

void MediaOsd::showContent(int durationMs)
{
    hideTimer_->stop();
    setContentOpacity(kWindowOpacity);
    // Map once and keep the surface mapped: Qt's hide() destroys the Wayland surface,
    // and the replacement never regains its layer-shell role, so a re-shown banner would
    // appear as a normal window (or not at all). Hiding is painted (alpha 0).
    if (!isVisible()) {
        show();
    }
    update();
    hideTimer_->start(durationMs);
}

void MediaOsd::startFade()
{
    fadeTo(0.0, kFadeDurationMs);
}

void MediaOsd::setArtwork(const QString &artUrl)
{
    if (artUrl.isEmpty()) {
        artworkUrl_.clear();
        artwork_ = QPixmap();
        return;
    }
    if (artUrl == artworkUrl_ && !artwork_.isNull()) {
        return;
    }
    artworkUrl_ = artUrl;
    artwork_ = QPixmap();

    const QUrl parsed(artUrl);
    if (parsed.isLocalFile()) {
        const QImage image(parsed.toLocalFile());
        if (!image.isNull()) {
            artwork_ = QPixmap::fromImage(image);
        }
        return;
    }
    if (artUrl.startsWith(QLatin1String("data:"))) {
        const int comma = artUrl.indexOf(QLatin1Char(','));
        if (comma < 0) {
            return;
        }
        const QByteArray raw = QByteArray::fromBase64(artUrl.mid(comma + 1).toLatin1());
        QImage image;
        if (!raw.isEmpty() && image.loadFromData(raw)) {
            artwork_ = QPixmap::fromImage(image);
        }
        return;
    }
    if (parsed.scheme() != QLatin1String("https") && parsed.scheme() != QLatin1String("http")) {
        return;
    }

    if (!network_) {
        network_ = new QNetworkAccessManager(this);
    }
    QNetworkRequest request(parsed);
    request.setTransferTimeout(5000);
    QNetworkReply *reply = network_->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, artUrl]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError || artUrl != artworkUrl_) {
            return;
        }
        QImage image;
        if (image.loadFromData(reply->readAll())) {
            artwork_ = QPixmap::fromImage(image);
            update();
        }
    });
}

void MediaOsd::paintContent(QPainter &painter)
{
    const qreal alpha = contentOpacity();
    if (alpha <= 0.001) {
        return;
    }

    // The overlay sits on arbitrary video, so its own ink and fill follow the
    // theme roles instead of hard-coded black and white.
    QColor background = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
    background.setAlpha(qRound(kBackgroundAlpha * 255 * alpha));
    painter.fillRect(rect(), background);

    QFont titleFont = QApplication::font();
    titleFont.setWeight(QFont::Bold);
    titleFont.setPointSize(27);

    QFont artistFont = QApplication::font();
    artistFont.setWeight(QFont::Bold);
    artistFont.setPointSize(17);

    QFont timeFont(QStringLiteral("Monospace"));
    timeFont.setPointSize(15);
    timeFont.setBold(true);

    const QFontMetrics titleMetrics(titleFont);
    const QFontMetrics artistMetrics(artistFont);
    const QFontMetrics timeMetrics(timeFont);

    const int titleHeight = titleMetrics.height();
    const int artistHeight = artistMetrics.height();
    const int timeHeight = timeMetrics.height();
    const int barBlock = seek_ ? kProgressTopMargin + kProgressHeight + kProgressBottomMargin : 0;

    int stackHeight = titleHeight + kSpacing + artistHeight;
    if (seek_) {
        stackHeight += kSpacing + timeHeight + barBlock;
    }

    // The artwork and the text column are centred together as one block, with
    // the cover immediately beside the title/artist stack rather than isolated
    // at the left edge of the banner.
    const QString titleText = cleanText(title_);
    const QString artistText = cleanText(artist_);
    const int artOffset = artwork_.isNull() ? 0 : kArtSize + kArtGap;
    const int maxTextWidth = qMax(1, width() - kSideMargin * 2 - artOffset);
    int textWidth = qMax(titleMetrics.horizontalAdvance(titleText),
                         artistMetrics.horizontalAdvance(artistText));
    if (seek_) {
        textWidth = qMax(textWidth, timeMetrics.horizontalAdvance(timeText_));
        textWidth = qMax(textWidth, qCeil(qMin<qreal>(width() * 0.25, maxTextWidth)));
    }
    textWidth = qBound(1, textWidth, maxTextWidth);

    const int contentWidth = artOffset + textWidth;
    const int contentLeft = (width() - contentWidth) / 2;
    const QRectF artRect(contentLeft, (height() - kArtSize) / 2.0, kArtSize, kArtSize);
    const int textLeft = contentLeft + artOffset;

    int y = (height() - stackHeight) / 2;

    const auto ink = [alpha](CommonUi::ColorRole role) {
        QColor color = CommonUi::themeColor(role);
        color.setAlpha(qRound(255 * alpha));
        return color;
    };

    if (!artwork_.isNull()) {
        QPainterPath clip;
        clip.addRoundedRect(artRect, kArtRadius, kArtRadius);
        painter.save();
        painter.setOpacity(alpha);
        painter.setClipPath(clip);
        const QPixmap scaled = artwork_.scaled(artRect.size().toSize(),
                                               Qt::KeepAspectRatioByExpanding,
                                               Qt::SmoothTransformation);
        const QRect source((scaled.width() - qRound(artRect.width())) / 2,
                           (scaled.height() - qRound(artRect.height())) / 2,
                           qRound(artRect.width()),
                           qRound(artRect.height()));
        painter.drawPixmap(artRect.topLeft(), scaled, source);
        painter.restore();
    }

    painter.setFont(titleFont);
    painter.setPen(ink(CommonUi::ColorRole::PrimaryText));
    painter.drawText(QRect(textLeft, y, textWidth, titleHeight),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     titleMetrics.elidedText(titleText, Qt::ElideRight, textWidth));
    y += titleHeight + kSpacing;

    painter.setFont(artistFont);
    painter.setPen(ink(CommonUi::ColorRole::SecondaryText));
    painter.drawText(QRect(textLeft, y, textWidth, artistHeight),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     artistMetrics.elidedText(artistText, Qt::ElideRight, textWidth));
    y += artistHeight + kSpacing;

    if (!seek_) {
        return;
    }

    painter.setFont(timeFont);
    painter.setPen(ink(CommonUi::ColorRole::PrimaryText));
    painter.drawText(QRect(textLeft, y, textWidth, timeHeight),
                     Qt::AlignHCenter | Qt::AlignVCenter,
                     timeMetrics.elidedText(timeText_, Qt::ElideRight, textWidth));
    y += timeHeight + kProgressTopMargin;

    const qreal barWidth = qMin<qreal>(width() * 0.25, textWidth);
    const QRectF track(textLeft + (textWidth - barWidth) / 2.0, y, barWidth, kProgressHeight);
    const qreal radius = kProgressHeight / 2.0;

    painter.setPen(Qt::NoPen);
    QColor trackFill = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
    trackFill.setAlpha(qRound(255 * kTrackAlpha * alpha));
    painter.setBrush(trackFill);
    painter.drawRoundedRect(track, radius, radius);

    if (hasProgress_ && progress_ > 0.0) {
        QRectF fill = track;
        fill.setWidth(barWidth * progress_);
        QColor progressFill = CommonUi::themeColor(CommonUi::ColorRole::Accent);
        progressFill.setAlpha(qRound(255 * kFillAlpha * alpha));
        painter.setBrush(progressFill);
        painter.drawRoundedRect(fill, radius, radius);
    }
}
