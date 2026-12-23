#include "common-qt/media_header_panel.h"

#include <common-qt/theme.h>

#include <QBoxLayout>
#include <common-qt/widgets.h>
#include <QSizePolicy>


namespace CommonUi {

namespace {
constexpr int kScoreBadgeSize = 36;
constexpr int kScoreBadgeMargin = 8;
}
MediaHeaderPanel::MediaHeaderPanel(Layout layout, QWidget *parent)
    : QFrame(parent), m_layout(layout) {
  auto *root = new QBoxLayout(layout == Layout::PosterAboveSynopsis ? QBoxLayout::TopToBottom
                                                                    : QBoxLayout::LeftToRight,
                              this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(layout == Layout::PosterAboveSynopsis ? 8 : 10);

  m_posterLabel = new QLabel(this);
  m_posterLabel->setAlignment(Qt::AlignCenter);
  m_posterLabel->setCursor(Qt::PointingHandCursor);
  m_posterLabel->setFixedHeight(m_posterHeight);
  m_posterLabel->setMinimumWidth(m_posterMinimumWidth);
  m_posterLabel->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  // The poster slot: a panel behind the artwork, painted by the style.
  setStyleVariant(m_posterLabel, StyleVariant::Panel);
  m_posterLabel->installEventFilter(this);
  root->addWidget(m_posterLabel, 0, Qt::AlignTop);

  m_synopsisEdit = new QPlainTextEdit(this);
  m_synopsisEdit->setReadOnly(true);
  m_synopsisEdit->setFocusPolicy(Qt::ClickFocus);
  m_synopsisEdit->setPlaceholderText(QStringLiteral("Synopsis will appear here…"));
  m_synopsisEdit->setFixedHeight(m_posterHeight);
  setStyleVariant(m_synopsisEdit, StyleVariant::MultilineMuted);
  root->addWidget(m_synopsisEdit, 1);

  if (layout == Layout::PosterAboveSynopsis) {
    m_posterLabel->setAlignment(Qt::AlignCenter);
    root->setAlignment(Qt::AlignHCenter);
  }

  clearPoster();
}

void MediaHeaderPanel::setPosterHeight(int height) {
  if (height <= 0 || m_posterHeight == height) {
    return;
  }
  m_posterHeight = height;
  m_posterLabel->setFixedHeight(height);
  if (m_synopsisEdit->height() == 0 || m_layout == Layout::PosterBesideSynopsis) {
    m_synopsisEdit->setFixedHeight(height);
  }
  if (!m_posterLabel->pixmap().isNull()) {
    setPoster(m_posterLabel->pixmap());
  } else {
    updatePosterWidth();
  }
}

void MediaHeaderPanel::setPosterMinimumWidth(int width) {
  m_posterMinimumWidth = std::max(0, width);
  m_posterLabel->setMinimumWidth(m_posterMinimumWidth);
  updatePosterWidth();
}

void MediaHeaderPanel::setPosterMaximumWidth(int width) {
  m_posterMaximumWidth = std::max(0, width);
  updatePosterWidth();
}

void MediaHeaderPanel::setPosterFixedWidth(int width) {
  m_posterFixedWidth = std::max(0, width);
  updatePosterWidth();
}

void MediaHeaderPanel::setPosterAlignment(Qt::Alignment alignment) {
  m_posterLabel->setAlignment(alignment);
  if (auto *layout = qobject_cast<QBoxLayout *>(this->layout())) {
    layout->setAlignment(m_posterLabel, alignment);
  }
}

void MediaHeaderPanel::setPosterPlaceholder(const QString &text) {
  m_posterPlaceholder = text;
  if (m_posterLabel->pixmap().isNull()) {
    clearPoster();
  }
}

void MediaHeaderPanel::updatePosterWidth() {
  if (m_posterFixedWidth > 0) {
    m_posterLabel->setFixedWidth(m_posterFixedWidth);
    return;
  }
  if (m_posterLabel->pixmap().isNull()) {
    m_posterLabel->setFixedWidth(std::max(m_posterMinimumWidth, 180));
    return;
  }
  m_posterLabel->setFixedWidth(std::max(m_posterMinimumWidth, m_posterLabel->pixmap().width()));
}

void MediaHeaderPanel::setPoster(const QPixmap &pixmap) {
  if (pixmap.isNull()) {
    clearPoster();
    return;
  }

  QPixmap fitted;
  int width = 0;
  if (m_posterFixedWidth > 0) {
    fitted = pixmap.scaled(m_posterFixedWidth, m_posterHeight, Qt::KeepAspectRatio,
                           Qt::SmoothTransformation);
    width = m_posterFixedWidth;
  } else {
    fitted = pixmap.scaledToHeight(m_posterHeight, Qt::SmoothTransformation);
    width = std::max(m_posterMinimumWidth, fitted.width());
    if (m_posterMaximumWidth > 0 && width > m_posterMaximumWidth) {
      fitted = pixmap.scaledToWidth(m_posterMaximumWidth, Qt::SmoothTransformation);
      if (fitted.height() > m_posterHeight) {
        fitted = pixmap.scaled(m_posterMaximumWidth, m_posterHeight, Qt::KeepAspectRatio,
                               Qt::SmoothTransformation);
      }
      width = m_posterMaximumWidth;
    }
  }

  m_posterLabel->setText(QString());
  m_posterLabel->setFixedWidth(std::max(1, width));
  m_posterLabel->setPixmap(fitted);
  positionScoreBadge();
}

void MediaHeaderPanel::clearPoster() {
  m_posterLabel->setPixmap(QPixmap());
  m_posterLabel->setText(m_posterPlaceholder);
  updatePosterWidth();
  positionScoreBadge();
}

QPixmap MediaHeaderPanel::posterPixmap() const {
  return m_posterLabel->pixmap();
}

void MediaHeaderPanel::setSynopsisVisible(bool visible) {
  m_synopsisEdit->setVisible(visible);
}

bool MediaHeaderPanel::isSynopsisVisible() const {
  return m_synopsisEdit->isVisibleTo(this);
}

void MediaHeaderPanel::setSynopsis(const QString &text) {
  m_synopsisEdit->setPlainText(text);
}

void MediaHeaderPanel::clearSynopsis() {
  m_synopsisEdit->clear();
}

void MediaHeaderPanel::setSynopsisHeight(int height) {
  m_synopsisEdit->setFixedHeight(std::max(0, height));
}

void MediaHeaderPanel::setScore(int percent) {
  if (percent <= 0) {
    clearScore();
    return;
  }
  if (!m_scoreBadge) {
    m_scoreBadge = new QLabel(m_posterLabel);
    m_scoreBadge->setAlignment(Qt::AlignCenter);
    m_scoreBadge->setFixedSize(kScoreBadgeSize, kScoreBadgeSize);
  }

  const QColor background = scoreColor(percent / 10.0);
  const QColor textColor = contrastTextColor(background);
  m_scoreBadge->setText(QString::number(percent) + QStringLiteral("%"));
  // A score disc: the rating's own colour is the fill (it is data, the same
  // palette the heatmap cells use), the surface colour rings it at two pixels,
  // and the ink is the one that stays readable on that fill.
  setInstanceColors(m_scoreBadge, background, themeColor(ColorRole::Surface), textColor);
  setInstanceRadius(m_scoreBadge, -1);
  setInstanceBorderWidth(m_scoreBadge, 2);
  setTextStyle(m_scoreBadge, {ColorRole::PrimaryText, FontScale::Xxs, true});
  m_scoreBadge->show();
  positionScoreBadge();
}

void MediaHeaderPanel::clearScore() {
  if (m_scoreBadge) {
    m_scoreBadge->hide();
    m_scoreBadge->deleteLater();
    m_scoreBadge = nullptr;
  }
}

void MediaHeaderPanel::positionScoreBadge() {
  if (!m_scoreBadge || m_scoreBadge->parentWidget() != m_posterLabel) {
    return;
  }
  m_scoreBadge->move(m_posterLabel->width() - m_scoreBadge->width() - kScoreBadgeMargin,
                     kScoreBadgeMargin);
  m_scoreBadge->raise();
}

bool MediaHeaderPanel::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_posterLabel) {
    if (event->type() == QEvent::Resize) {
      positionScoreBadge();
    } else if (event->type() == QEvent::MouseButtonRelease) {
      auto *mouseEvent = static_cast<QMouseEvent *>(event);
      if (mouseEvent->button() == Qt::LeftButton) {
        emit posterClicked();
        return true;
      }
    }
  }
  return QFrame::eventFilter(watched, event);
}

}