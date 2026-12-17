#pragma once

#include "osd_window.h"

#include <QPixmap>
#include <QString>

class QNetworkAccessManager;
class QTimer;

/// Full-width top banner with track metadata and seek progress.
class MediaOsd : public OsdWindow
{
    Q_OBJECT

public:
    explicit MediaOsd(QScreen *screen, QWidget *parent = nullptr);

    void updateSong(const QString &title, const QString &artist, const QString &artUrl = {});
    void updateSeek(const QString &timeText,
                    const QString &title,
                    const QString &artist,
                    bool hasProgress,
                    double progress,
                    const QString &artUrl = {});

protected:
    void paintContent(QPainter &painter) override;

private:
    void showContent(int durationMs);
    void startFade();
    /// Loads album art or a video-frame preview: local file, data URL, or http(s).
    void setArtwork(const QString &artUrl);
    static QString cleanText(const QString &text);

    QString title_;
    QString artist_;
    QString timeText_;
    bool seek_ = false;
    bool hasProgress_ = false;
    double progress_ = 0.0;
    QPixmap artwork_;
    QString artworkUrl_;
    QNetworkAccessManager *network_ = nullptr;
    QTimer *hideTimer_ = nullptr;
};
