#pragma once

#include "osd_window.h"

#include <QPixmap>
#include <QSize>

/// Red neon square shown while the microphone is muted.
class MicOsd : public OsdWindow
{
    Q_OBJECT

public:
    explicit MicOsd(QScreen *screen, QWidget *parent = nullptr);

    void setMuted(bool muted, bool force = false);
    bool isMuted() const;

protected:
    void paintContent(QPainter &painter) override;

private:
    void cacheIcon();

    QPixmap icon_;
    QSize iconSize_;
    bool muted_ = false;
};
