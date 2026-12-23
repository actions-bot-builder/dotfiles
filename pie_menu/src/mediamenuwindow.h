#pragma once

#include "mediahubclient.h"

#include <QHash>
#include <QList>
#include <QPointer>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QWidget>
#include <chrono>
#include <optional>
#include <vector>

class QScreen;

namespace CommonUi {
class ConfirmButton;
}

/// Cursor-anchored overlay for recent browser and MPRIS media with per-card playback controls.
class MediaMenuWindow : public QWidget {
    Q_OBJECT
public:
    explicit MediaMenuWindow(QScreen *targetScreen = nullptr,
                             std::optional<QPointF> initialCursorPos = std::nullopt,
                             QWidget *parent = nullptr);
    ~MediaMenuWindow() override;

    static void closeAllWindows();
    bool isMenuHost() const { return m_isMenuHost; }

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    enum class HitKind {
        None,
        PauseAll,
        CardBody,
        Volume,
        VolumeSlider,
    };

    struct CardLayout {
        QString playerId;
        QRectF cardRect;
        QRectF thumbRect;
        QRectF seekRect;
        QRectF timeRect;
        QRectF volumeBtn;
        QRectF closeBtn;
    };

    struct Layout {
        QRectF panelRect;
        QRectF pauseAllBtn;
        QRectF listClipRect;
        std::vector<CardLayout> cards;
        double maxScroll = 0.0;
    };

    struct HitResult {
        HitKind kind = HitKind::None;
        int cardIndex = -1;
        QRectF hitRect;
    };

    static MediaHubClient &sharedClient();
    Layout computeLayout(const QRectF &screen) const;
    HitResult hitTest(const Layout &layout, const std::optional<QPointF> &pos) const;
    void updateCloseButtons(const Layout &layout);
    void closePlayer(const QString &playerId);
    void focusPlayer(const BrowserMediaPlayer &player);
    void clampScroll();
    void setupFonts();

    std::chrono::steady_clock::time_point m_startTime;
    QScreen *m_targetScreen = nullptr;
    std::optional<QPointF> m_cursorPos;
    std::optional<QPointF> m_lastHoverPos;
    QHash<QString, QPointer<CommonUi::ConfirmButton>> m_closeButtons;
    bool m_isMenuHost = false;
    bool m_isVolumeSliderDragging = false;
    QString m_volumeSliderPlayerId;

    int m_selectedIndex = 0;
    QString m_selectedPlayerId;
    double m_scrollOffset = 0.0;

    QString m_uiFontFamily;
    bool m_hasNerdFont = false;

    static QList<MediaMenuWindow *> s_instances;
};
