#include "piemenuwindow.h"

#include "piemenuwindow_internal.h"

#include <common-qt/prelude.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>


QColor adjustHoverColor(const QColor &c) {
    const double lum = 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
    return (lum > 140.0) ? CommonUi::ColorUtils::darken(c, 0.15)
                         : CommonUi::ColorUtils::lighten(c, 0.15);
}

QColor adjustActiveColor(const QColor &c) {
    const double lum = 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
    return (lum > 140.0) ? CommonUi::ColorUtils::darken(c, 0.25)
                         : CommonUi::ColorUtils::lighten(c, 0.25);
}

const char *iconSymbol(const QString &iconName, bool nerdFontAvailable) {
    if (!nerdFontAvailable) {
        return "•";
    }
    const QString s = iconName.toLower();
    if (s.contains(QStringLiteral("timer")) || s.contains(QStringLiteral("clock"))) return "";
    if (s.contains(QStringLiteral("stop"))) return "";
    if (s.contains(QStringLiteral("code")) || s.contains(QStringLiteral("visual-studio"))) return "";
    if (s.contains(QStringLiteral("terminal")) || s.contains(QStringLiteral("foot"))) return "";
    if (s.contains(QStringLiteral("folder"))) return "";
    if (s.contains(QStringLiteral("bookmark"))) return "";
    if (s.contains(QStringLiteral("music"))) return "";
    if (s.contains(QStringLiteral("monitor")) || s.contains(QStringLiteral("system"))) return "";
    if (s.contains(QStringLiteral("video")) || s.contains(QStringLiteral("mpv"))) return "";
    if (s.contains(QStringLiteral("clipboard")) || s.contains(QStringLiteral("paste")) ||
        s.contains(QStringLiteral("copy"))) return "";
    if (s.contains(QStringLiteral("search"))) return "";
    if (s.contains(QStringLiteral("audio")) || s.contains(QStringLiteral("headphone"))) return "";
    if (s.contains(QStringLiteral("color"))) return "";
    if (s.contains(QStringLiteral("sleep"))) return "";
    if (s.contains(QStringLiteral("run")) || s.contains(QStringLiteral("utilities"))) return "";
    return "";
}

/// Rounded rectangle with an independent radius per corner, so a segmented
/// button can be round on the outside of the block and square where it meets
/// its neighbour.
QPainterPath roundedButtonPath(const QRectF &rect, double topLeft, double topRight,
                                      double bottomRight, double bottomLeft) {
    QPainterPath path;
    path.moveTo(rect.left() + topLeft, rect.top());
    if (topRight > 0.0) {
        path.lineTo(rect.right() - topRight, rect.top());
        path.arcTo(QRectF(rect.right() - 2 * topRight, rect.top(), 2 * topRight, 2 * topRight),
                   90.0, -90.0);
    } else {
        path.lineTo(rect.right(), rect.top());
    }
    if (bottomRight > 0.0) {
        path.lineTo(rect.right(), rect.bottom() - bottomRight);
        path.arcTo(QRectF(rect.right() - 2 * bottomRight, rect.bottom() - 2 * bottomRight,
                          2 * bottomRight, 2 * bottomRight),
                   0.0, -90.0);
    } else {
        path.lineTo(rect.right(), rect.bottom());
    }
    if (bottomLeft > 0.0) {
        path.lineTo(rect.left() + bottomLeft, rect.bottom());
        path.arcTo(QRectF(rect.left(), rect.bottom() - 2 * bottomLeft, 2 * bottomLeft,
                          2 * bottomLeft),
                   270.0, -90.0);
    } else {
        path.lineTo(rect.left(), rect.bottom());
    }
    if (topLeft > 0.0) {
        path.lineTo(rect.left(), rect.top() + topLeft);
        path.arcTo(QRectF(rect.left(), rect.top(), 2 * topLeft, 2 * topLeft), 180.0, -90.0);
    } else {
        path.lineTo(rect.left(), rect.top());
    }
    path.closeSubpath();
    return path;
}

void PieMenuWindow::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    painter.fillRect(rect(), QColor(0, 0, 0, 1));

    if (!m_isMenuHost) {
        bool anyHost = false;
        for (auto *w : s_instances) {
            if (w->m_isMenuHost) {
                anyHost = true;
                break;
            }
        }
        if (!anyHost) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - m_startTime).count();
            if (elapsed > 120) {
                if (s_instances.size() == 1 ||
                    m_targetScreen == QGuiApplication::primaryScreen()) {
                    m_isMenuHost = true;
                    m_cursorPos = rect().center();
                    QTimer::singleShot(0, this, [this]() {
                        raise();
                        activateWindow();
                    });
                } else {
                    return;
                }
            } else {
                QTimer::singleShot(10, this, [this]() { update(); });
                return;
            }
        } else {
            return;
        }
    }

    if (!m_cursorPos.has_value()) {
        m_cursorPos = rect().center();
    }

    const auto layout = computeLayout(rect());
    const HitResult hit = hitTest(layout, m_lastHoverPos);

    for (const auto &bar : layout.bars) {
        const bool isDim = (bar.kind == BarData::Kind::WlDim);
        const bool isHovered = isDim
                                   ? (hit.type == HitType::DimBar)
                                   : (hit.type == HitType::Bar && hit.index == bar.monitorIndex);

        const QRectF shadowRect = bar.rect.adjusted(-2.0, -3.0 + 2.0, 2.0, 3.0 + 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(SHADOW_COLOR);
        painter.drawRoundedRect(shadowRect, 8.0, 8.0);

        const QColor borderCol = isHovered ? BUTTON_HOVER_BORDER : BORDER_COLOR;
        const double borderW = isHovered ? 1.5 : 1.2;
        painter.setPen(QPen(borderCol, borderW));
        painter.setBrush(PANEL_BG);
        painter.drawRoundedRect(bar.rect, 8.0, 8.0);

        const QRectF trackRect = bar.rect.adjusted(3.0, 4.0, -3.0, -4.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(BUTTON_NORMAL_BG);
        painter.drawRoundedRect(trackRect, 6.0, 6.0);

        const uint32_t pct = isDim
                                 ? std::clamp(m_dimBrightness, 10u, 100u)
                                 : std::clamp(m_monitors[bar.monitorIndex].brightness, 0u, 100u);
        const double fillH = trackRect.height() * (pct / 100.0);
        if (fillH > 1.0) {
            const QRectF fillRect(trackRect.left(), trackRect.bottom() - fillH, trackRect.width(), fillH);
            const QColor fillCol = isDim
                                       ? (isHovered ? DIM_HOVER_COLOR : DIM_FILL_COLOR)
                                       : (isHovered ? BRIGHTNESS_HOVER_COLOR : BRIGHTNESS_FILL_COLOR);
            painter.setBrush(fillCol);
            painter.drawRoundedRect(fillRect, 6.0, 6.0);
        }

        QFont pctFont(m_monoFontFamily);
        pctFont.setPointSizeF(8.0);
        pctFont.setBold(true);
        painter.setFont(pctFont);
        painter.setPen(TEXT_COLOR);
        const QRectF pctRect(bar.rect.left(), bar.rect.top() + 4.0, bar.rect.width(), 18.0);
        painter.drawText(pctRect, Qt::AlignCenter, QStringLiteral("%1%").arg(pct));

        QFont iconFont = font();
        iconFont.setPointSizeF(10.5);
        iconFont.setBold(true);
        painter.setFont(iconFont);
        painter.setPen(MONITOR_ICON_COLOR);
        const char *iconSym = isDim
                                  ? (m_hasNerdFont ? "" : "DIM")
                                  : (m_hasNerdFont
                                         ? m_monitors[bar.monitorIndex].icon
                                         : (m_monitors[bar.monitorIndex].monitorType == MonitorType::InternalBacklight ? "INT" : "EXT"));
        const QString iconText = QString::fromUtf8(iconSym);
        const QFontMetrics iconMetrics(iconFont);
        const double iconWidth = iconMetrics.horizontalAdvance(iconText);
        const QRectF iconRect(bar.rect.center().x() - iconWidth / 2.0, bar.rect.bottom() - 22.0,
                              iconWidth, 18.0);
        painter.drawText(iconRect, Qt::AlignHCenter | Qt::AlignVCenter, iconText);

        QString displayName = isDim ? QStringLiteral("wl-dim") : m_monitors[bar.monitorIndex].name;
        if (displayName.size() > 14) {
            displayName = displayName.left(13) + QString::fromUtf8("…");
        }

        QFont nameFont(m_monoFontFamily);
        nameFont.setPointSizeF(8.5);
        nameFont.setBold(true);
        const QFontMetrics fm(nameFont);
        const QRectF textBounds = fm.boundingRect(displayName);
        const double tw = textBounds.width();
        const double th = textBounds.height();

        painter.save();
        painter.translate(bar.rect.center().x(), bar.rect.center().y());
        painter.rotate(-90.0);
        painter.setFont(nameFont);

        const QRectF drawTarget(-tw / 2.0, -th / 2.0, tw, th);
        // The bar labels sit on an arbitrary wallpaper, so the shadow and the
        // ink come from the theme instead of a fixed dark/white pair.
        QColor shadowInk = CommonUi::themeColor(CommonUi::ColorRole::WindowBackground);
        shadowInk.setAlpha(180);
        painter.setPen(shadowInk);
        painter.drawText(drawTarget.translated(0.8, 0.8), Qt::AlignCenter, displayName);

        QColor labelInk = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
        labelInk.setAlpha(235);
        painter.setPen(labelInk);
        painter.drawText(drawTarget, Qt::AlignCenter, displayName);
        painter.restore();
    }

    // Paint floating settings button below first monitor brightness bar
    if (layout.settingsRect.isValid()) {
        const bool isHovered = (hit.type == HitType::SettingsButton);
        const QRectF &sRect = layout.settingsRect;

        const QRectF shadowRect = sRect.adjusted(-2.0, -3.0 + 2.0, 2.0, 3.0 + 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(SHADOW_COLOR);
        painter.drawRoundedRect(shadowRect, 8.0, 8.0);

        const QColor borderCol = isHovered ? BUTTON_HOVER_BORDER : BORDER_COLOR;
        const double borderW = isHovered ? 1.5 : 1.2;
        painter.setPen(QPen(borderCol, borderW));
        painter.setBrush(isHovered ? BUTTON_HOVER_BG : PANEL_BG);
        painter.drawRoundedRect(sRect, 8.0, 8.0);

        const QIcon sIcon = CommonUi::Icons::settings();
        if (!sIcon.isNull()) {
            constexpr int iconSize = 20;
            const QRect iconRect(qRound(sRect.center().x() - iconSize / 2.0),
                                 qRound(sRect.center().y() - iconSize / 2.0),
                                 iconSize, iconSize);
            sIcon.paint(&painter, iconRect);
        } else {
            QFont iconFont = font();
            iconFont.setPointSizeF(12.0);
            iconFont.setBold(true);
            painter.setFont(iconFont);
            painter.setPen(isHovered ? TEXT_COLOR : MUTED_TEXT_COLOR);
            const char *sym = m_hasNerdFont ? "" : "⚙";
            painter.drawText(sRect, Qt::AlignCenter, QString::fromUtf8(sym));
        }
    }

    for (const auto &panel : layout.panels) {
        if (panel.anchorRect.isValid() && !panel.buttons.empty()) {
            const double x1 = panel.anchorRect.right();
            const double ly = panel.buttons[0].center().y();
            const double x2 = panel.buttons[0].left();
            if (x2 > x1) {
                painter.setPen(QPen(ACCENT_COLOR, 2.0));
                painter.drawLine(QPointF(x1, ly), QPointF(x2, ly));
            }
        }
    }

    for (const auto &panel : layout.panels) {
        const QRectF shadowRect = panel.rect.adjusted(-3.0, -4.0 + 2.0, 3.0, 4.0 + 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(SHADOW_COLOR);
        painter.drawRoundedRect(shadowRect, 12.0, 12.0);

        painter.setPen(QPen(BORDER_COLOR, 1.2));
        painter.setBrush(PANEL_BG);
        painter.drawRoundedRect(panel.rect, 10.0, 10.0);

        if (panel.hasHeader) {
            const QRectF hRect = headerRect(panel.rect);
            const bool isHeaderHovered = (hit.type == HitType::Header && hit.level == panel.level);
            if (isHeaderHovered) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(HEADER_HOVER_BG);
                painter.drawRoundedRect(hRect, 6.0, 6.0);
            }

            QFont hIconFont = font();
            hIconFont.setPointSizeF(11.5);
            hIconFont.setBold(true);
            painter.setFont(hIconFont);
            painter.setPen(isHeaderHovered ? ACCENT_COLOR : MUTED_TEXT_COLOR);
            painter.drawText(QRectF(hRect.left() + 8.0, hRect.top(), 16.0, hRect.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8("‹"));

            QFont hLabelFont(m_monoFontFamily);
            hLabelFont.setPointSizeF(10.5);
            hLabelFont.setBold(true);
            painter.setFont(hLabelFont);
            painter.drawText(QRectF(hRect.left() + 22.0, hRect.top(), hRect.width() - 26.0, hRect.height()),
                             Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, panel.label);

            const double sepY = panel.rect.top() + PANEL_PADDING + PANEL_HEADER_HEIGHT + PANEL_HEADER_SPACING * 0.5;
            painter.setPen(QPen(BORDER_COLOR, 1.0));
            painter.drawLine(QPointF(panel.rect.left() + PANEL_PADDING, sepY),
                             QPointF(panel.rect.right() - PANEL_PADDING, sepY));
        }

        for (size_t btnIdx = 0; btnIdx < static_cast<size_t>(panel.items.size()) && btnIdx < panel.buttons.size(); ++btnIdx) {
            const auto &item = panel.items[btnIdx];
            const QRectF &bRect = panel.buttons[btnIdx];
            const bool isHovered = !item.isPreview && (hit.type == HitType::Button && hit.level == panel.level && hit.index == btnIdx);
            const QRectF noTestsRect = btnIdx < panel.noTestsButtons.size() ? panel.noTestsButtons[btnIdx] : QRectF();
            const bool isNoTestsHovered = noTestsRect.isValid() && (hit.type == HitType::NoTestsButton &&
                                                                    hit.level == panel.level &&
                                                                    hit.index == btnIdx);
            const QRectF peekRect = btnIdx < panel.peekButtons.size() ? panel.peekButtons[btnIdx] : QRectF();
            const bool isPeekHovered = peekRect.isValid() && (hit.type == HitType::PeekButton &&
                                                              hit.level == panel.level &&
                                                              hit.index == btnIdx);
            const bool isActive = !item.isPreview && isActiveBranch(panel.level, btnIdx);

            QColor bg;
            QColor borderCol;
            double borderW = 1.0;
            QColor textCol;

            const auto customColor =
                item.color.isEmpty() ? std::nullopt
                                     : CommonUi::ColorUtils::parseHexColor(item.color);
            if (customColor.has_value()) {
                if (isHovered) {
                    bg = adjustHoverColor(*customColor);
                    borderCol = BUTTON_HOVER_BORDER;
                    borderW = 1.5;
                } else if (isActive) {
                    bg = adjustActiveColor(*customColor);
                    borderCol = BUTTON_ACTIVE_BORDER;
                    borderW = 1.3;
                } else {
                    bg = *customColor;
                    borderCol = BORDER_COLOR;
                    borderW = 1.0;
                }
                textCol = CommonUi::ColorUtils::accessibleTextColor(bg);
            } else {
                if (isHovered) {
                    bg = BUTTON_HOVER_BG;
                    borderCol = BUTTON_HOVER_BORDER;
                    borderW = 1.5;
                    textCol = TEXT_COLOR;
                } else if (isActive) {
                    bg = BUTTON_ACTIVE_BG;
                    borderCol = BUTTON_ACTIVE_BORDER;
                    borderW = 1.3;
                    textCol = TEXT_COLOR;
                } else {
                    bg = BUTTON_NORMAL_BG;
                    borderCol = BORDER_COLOR;
                    borderW = 1.0;
                    textCol = MUTED_TEXT_COLOR;
                }
            }

            if (item.isPreview) {
                textCol = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
            }

            // The Peek segment is a second action, not part of the button's
            // hover state: it keeps a resting surface one step brighter than
            // the main button, so hovering the label never lights up both
            // halves of the row.
            const QColor restBg =
                customColor.has_value() ? *customColor : BUTTON_NORMAL_BG;
            const QColor restBorder = BORDER_COLOR;
            const QColor restText =
                customColor.has_value()
                    ? CommonUi::ColorUtils::accessibleTextColor(restBg)
                    : MUTED_TEXT_COLOR;

            const bool roundTop = btnIdx == 0 && !panel.hasHeader;
            const bool roundBottom = static_cast<qsizetype>(btnIdx + 1) == panel.items.size();
            const bool hasExtraSegments = noTestsRect.isValid() || peekRect.isValid();
            const double radius = PANEL_BUTTON_RADIUS;
            // The main button and its extra segments are one container: only the
            // outer corners are round, the shared edge stays square.
            const QPainterPath buttonPath =
                roundedButtonPath(bRect, roundTop ? radius : 0.0,
                                  (roundTop && !hasExtraSegments) ? radius : 0.0,
                                  (roundBottom && !hasExtraSegments) ? radius : 0.0,
                                  roundBottom ? radius : 0.0);
            painter.setPen(QPen(borderCol, borderW));
            painter.setBrush(bg);
            painter.drawPath(buttonPath);

            if (noTestsRect.isValid()) {
                QColor ntBg = CommonUi::ColorUtils::lighten(restBg, 0.08);
                QColor ntBorder = restBorder;
                double ntBorderW = 1.0;
                QColor ntText =
                    customColor.has_value()
                        ? CommonUi::ColorUtils::accessibleTextColor(ntBg)
                        : restText;
                if (isNoTestsHovered) {
                    ntBg = customColor.has_value() ? adjustHoverColor(*customColor)
                                                   : BUTTON_HOVER_BG;
                    ntBorder = BUTTON_HOVER_BORDER;
                    ntBorderW = 1.5;
                    ntText = customColor.has_value()
                                 ? CommonUi::ColorUtils::accessibleTextColor(ntBg)
                                 : TEXT_COLOR;
                }
                const QPainterPath ntPath =
                    roundedButtonPath(noTestsRect, 0.0, 0.0, 0.0, 0.0);
                painter.setPen(QPen(ntBorder, ntBorderW));
                painter.setBrush(ntBg);
                painter.drawPath(ntPath);

                QFont ntFont(m_monoFontFamily);
                ntFont.setPointSizeF(9.0);
                ntFont.setBold(true);
                painter.setFont(ntFont);
                painter.setPen(ntText);
                painter.drawText(noTestsRect.adjusted(2.0, 0.0, -2.0, 0.0),
                                 Qt::AlignCenter | Qt::TextSingleLine,
                                 QStringLiteral("No tests"));
            }

            if (peekRect.isValid()) {
                QColor peekBg = CommonUi::ColorUtils::lighten(restBg, 0.12);
                QColor peekBorder = restBorder;
                double peekBorderW = 1.0;
                QColor peekText =
                    customColor.has_value()
                        ? CommonUi::ColorUtils::accessibleTextColor(peekBg)
                        : restText;
                if (isPeekHovered) {
                    peekBg = customColor.has_value() ? adjustHoverColor(*customColor)
                                                    : BUTTON_HOVER_BG;
                    peekBorder = BUTTON_HOVER_BORDER;
                    peekBorderW = 1.5;
                    peekText = customColor.has_value()
                                   ? CommonUi::ColorUtils::accessibleTextColor(peekBg)
                                   : TEXT_COLOR;
                }
                const QPainterPath peekPath =
                    roundedButtonPath(peekRect, 0.0, roundTop ? radius : 0.0,
                                      roundBottom ? radius : 0.0, 0.0);
                painter.setPen(QPen(peekBorder, peekBorderW));
                painter.setBrush(peekBg);
                painter.drawPath(peekPath);

                QFont peekFont(m_monoFontFamily);
                peekFont.setPointSizeF(9.5);
                peekFont.setBold(true);
                painter.setFont(peekFont);
                painter.setPen(peekText);
                painter.drawText(peekRect.adjusted(2.0, 0.0, -4.0, 0.0),
                                 Qt::AlignCenter | Qt::TextSingleLine,
                                 QStringLiteral("Peek"));
            }

            if (!item.isPreview) {
                QFont iconFont = font();
                iconFont.setPointSizeF(12.0);
                iconFont.setBold(true);
                painter.setFont(iconFont);
                painter.setPen(textCol);
                const char *iconSym = iconSymbol(item.icon, m_hasNerdFont);
                painter.drawText(QRectF(bRect.left() + 12.0, bRect.top(), 20.0, bRect.height()),
                                 Qt::AlignLeft | Qt::AlignVCenter, QString::fromUtf8(iconSym));
            }

            QFont labelFont(m_monoFontFamily);
            labelFont.setPointSizeF(item.isPreview ? 8.5 : 10.5);
            labelFont.setBold(!item.isPreview);
            painter.setFont(labelFont);
            painter.setPen(textCol);

            QString labelText = item.label;
            if (item.submenu.has_value()) {
                labelText += QString::fromUtf8("  ›");
            }

            const double leftOffset = item.isPreview ? 16.0 : 36.0;

            if (item.isPreview) {
                painter.drawText(QRectF(bRect.left() + leftOffset, bRect.top() + 8.0, bRect.width() - leftOffset - 4.0, bRect.height() - 16.0),
                                 Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, labelText);
            } else {
                QFontMetricsF fm(labelFont);
                const QString elidedText = fm.elidedText(labelText, Qt::ElideRight, bRect.width() - leftOffset - 4.0);
                painter.drawText(QRectF(bRect.left() + leftOffset, bRect.top(), bRect.width() - leftOffset - 4.0, bRect.height()),
                                 Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, elidedText);
            }
        }
    }
}
