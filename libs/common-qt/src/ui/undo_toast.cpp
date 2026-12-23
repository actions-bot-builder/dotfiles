#include "common-qt/undo_toast.h"

#include "common-qt/design_tokens.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QPainter>
#include <QPainterPath>

#include "style/style_private.h"

namespace CommonUi {

UndoToast::UndoToast(const QString &title, QWidget *parent) : QFrame(parent), m_title(title) {
  setAttribute(Qt::WA_StyledBackground, false);
  setFixedHeight(scalePx(DesignTokens::Popover::ToastMinHeight));

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(scalePx(DesignTokens::Spacing::Space6),
                             scalePx(DesignTokens::Spacing::Space2),
                             scalePx(DesignTokens::Spacing::Space6),
                             scalePx(DesignTokens::Spacing::Space2));
  layout->setSpacing(scalePx(DesignTokens::Spacing::Space10));

  auto *label = new QLabel(QStringLiteral("Removed <b>%1</b>").arg(m_title), this);
  setTextStyle(label, {ColorRole::PrimaryText, FontScale::Sm});
  layout->addWidget(label, 1);

  auto *undoBtn = new QPushButton(QStringLiteral("Undo"), this);
  setStyleVariant(undoBtn, StyleVariant::Gold);
  connect(undoBtn, &QPushButton::clicked, this, [this]() {
    emit undoRequested();
    emit dismissed(this);
    deleteLater();
  });
  layout->addWidget(undoBtn);

  m_timer.setSingleShot(true);
  connect(&m_timer, &QTimer::timeout, this, [this]() {
    emit dismissed(this);
    deleteLater();
  });
  m_timer.start(DesignTokens::Motion::DurationToastDefaultMs);
}

void UndoToast::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const QRectF card = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
  const qreal radius = scalePx(DesignTokens::Popover::ToastRadius);
  QPainterPath path;
  path.addRoundedRect(card, radius, radius);
  painter.setClipPath(path);
  painter.fillPath(path, themeColor(ColorRole::Surface));
  painter.fillRect(QRectF(card.left(), card.top(), scalePx(DesignTokens::Popover::ToastAccentWidth),
                          card.height()),
                   themeColor(ColorRole::Error));
  painter.setClipping(false);
  StylePrivate::drawInsetShadow(&painter, card, radius);
}

}
