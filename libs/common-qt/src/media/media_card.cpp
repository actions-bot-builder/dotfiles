#include "common-qt/media_card.h"

#include <common-qt/media_header_panel.h>
#include <common-qt/theme.h>

#include <QLabel>
#include <QVBoxLayout>

namespace CommonUi {

MediaCard::MediaCard(QWidget *parent)
    : MediaCard(QMargins(8, 8, 8, 10), 8, QStringLiteral("[No artwork]"), parent) {}

MediaCard::MediaCard(const QMargins &contentMargins, int contentSpacing,
                     const QString &posterPlaceholder, QWidget *parent)
    : QFrame(parent) {
  setFrameShape(QFrame::NoFrame);
  setCursor(Qt::PointingHandCursor);
  setFocusPolicy(Qt::StrongFocus);
  setStyleVariant(this, StyleVariant::Card);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);

  m_contentLayout = new QVBoxLayout(this);
  m_contentLayout->setSizeConstraint(QLayout::SetMinimumSize);
  m_contentLayout->setContentsMargins(contentMargins);
  m_contentLayout->setSpacing(contentSpacing);

  m_headerPanel = new MediaHeaderPanel(MediaHeaderPanel::Layout::PosterAboveSynopsis, this);
  m_headerPanel->setPosterHeight(266);
  m_headerPanel->setPosterFixedWidth(188);
  m_headerPanel->setPosterPlaceholder(posterPlaceholder);
  m_headerPanel->setSynopsisVisible(false);
  m_contentLayout->addWidget(m_headerPanel, 0, Qt::AlignHCenter);
}

QLabel *MediaCard::posterLabel() const {
  return m_headerPanel->posterLabel();
}

void MediaCard::setPoster(const QPixmap &pixmap) {
  if (!pixmap.isNull()) {
    m_headerPanel->setPoster(pixmap);
  }
}

void MediaCard::setPosterHeight(int height) {
  m_headerPanel->setPosterHeight(height);
}

void MediaCard::setPosterFixedWidth(int width) {
  m_headerPanel->setPosterFixedWidth(width);
}

} // namespace CommonUi
