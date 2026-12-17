#pragma once

#include <common-qt/hover_popover.h>
#include <common-qt/theme.h>
#include <common-qt/popover_card.h>

#include <QFontMetrics>
#include <QGuiApplication>
#include <QLabel>
#include <QPoint>
#include <QRect>
#include <QScreen>
#include <QScrollArea>
#include <QString>
#include <QVBoxLayout>

#include <algorithm>

namespace CommonUi {

/// Themed text hover popover with auto-fitting dimensions, screen boundary
/// clamping, scroll area, and soft frame borders.
class TextPopover : public HoverPopover {
public:
  explicit TextPopover(QWidget *parent = nullptr) : HoverPopover(parent) {
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);

    // The card paints its own frame, so the container, the scroll area and the
    // label's box are all flat: only the text sits on the card.
    auto *content = new QWidget();
    content->setObjectName("textPopoverContent");
    makeFlat(content);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(4);

    m_scrollArea = new QScrollArea(content);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    makeFlat(m_scrollArea);

    auto *container = new QWidget(m_scrollArea);
    auto *containerLayout = new QVBoxLayout(container);
    containerLayout->setContentsMargins(0, 0, 0, 0);
    containerLayout->setSpacing(0);

    m_textLabel = new QLabel(container);
    makeFlat(m_textLabel);
    m_textLabel->setAttribute(Qt::WA_TranslucentBackground);
    m_textLabel->setAutoFillBackground(false);
    m_textLabel->setWordWrap(true);
    m_textLabel->setTextInteractionFlags(Qt::NoTextInteraction);
    // The card's body text: the primary ink one step down from the body size.
    setTextStyle(m_textLabel, {ColorRole::PrimaryText, FontScale::Sm});
    containerLayout->addWidget(m_textLabel);

    m_scrollArea->setWidget(container);
    // After setWidget(): QScrollArea turns autoFillBackground on for the widget
    // it is given, which would paint the window colour behind the text.
    makeFlat(container);
    layout->addWidget(m_scrollArea);
    setContentWidget(content);
  }

  void showText(const QString &text, const QPoint &globalPos) {
    m_textLabel->setText(text);

    const QRect screenGeom = QGuiApplication::screenAt(globalPos)
                                 ? QGuiApplication::screenAt(globalPos)->availableGeometry()
                                 : (QGuiApplication::primaryScreen()
                                        ? QGuiApplication::primaryScreen()->availableGeometry()
                                        : QRect(0, 0, 1920, 1080));

    // The label's own font, so the measured wrap is the painted one: the text
    // style sets the pixel size, and pointing this at a different size was how
    // the box came out wider than the text it held.
    const QFontMetrics fm(m_textLabel->font());
    int maxLineWidth = 0;
    for (const QString &line : text.split('\n')) {
      maxLineWidth = std::max(maxLineWidth, fm.horizontalAdvance(line));
    }

    const int maxAllowedWidth = std::min(640, screenGeom.width() - 40);
    int targetWidth = qBound(280, maxLineWidth + 40, 520);
    if (text.length() > 200) {
      targetWidth = std::min(maxAllowedWidth, std::max(targetWidth, 560));
    }
    if (text.length() > 400) {
      targetWidth = std::min(maxAllowedWidth, std::max(targetWidth, 620));
    }

    const int horizontalPadding = 32;
    const int textWidth = std::max(100, targetWidth - horizontalPadding);
    const QRect textBound = fm.boundingRect(QRect(0, 0, textWidth, 10000),
                                            Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignTop, text);
    const int verticalPadding = 28;
    const int neededHeight = textBound.height() + verticalPadding;
    const int maxAllowedHeight = std::max(120, screenGeom.height() - 40);
    const int targetHeight = qBound(verticalPadding, neededHeight, maxAllowedHeight);

    setFixedSize(targetWidth, targetHeight);
    showAt(globalPos);
  }

  void showNotes(const QString &notes, const QPoint &globalPos) {
    showText(notes, globalPos);
  }

protected:
  void paintEvent(QPaintEvent *) override {
    CommonUi::paintPopoverFrame(this, QColor());
  }

private:
  QScrollArea *m_scrollArea = nullptr;
  QLabel *m_textLabel = nullptr;
};

}
