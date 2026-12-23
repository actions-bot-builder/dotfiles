#pragma once

#include "cover_thumbs.h"

#include <common-qt/hover_popover.h>
#include <common-qt/popover_card.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPixmap>
#include <QVBoxLayout>
#include <QWidget>

// Artist hint and playlist popovers for the track table.

class ArtistHintPopover : public CommonUi::HoverPopover {
public:
  explicit ArtistHintPopover(QWidget *parent = nullptr) : CommonUi::HoverPopover(parent) {
    setObjectName(QStringLiteral("artistHintPopover"));
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto *content = new QWidget(this);
    CommonUi::makeFlat(content);
    auto *layout = new QHBoxLayout(content);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(8);

    m_avatar = new QLabel(content);
    m_avatar->setObjectName(QStringLiteral("artistHintAvatar"));
    m_avatar->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_avatar->setAlignment(Qt::AlignCenter);
    m_avatar->hide();
    layout->addWidget(m_avatar, 0, Qt::AlignVCenter);

    m_text = new QLabel(content);
    m_text->setTextFormat(Qt::PlainText);
    CommonUi::setTextStyle(m_text,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm});
    layout->addWidget(m_text, 1);
    setContentWidget(content);
  }

  void showHint(const QString &text, const QImage &avatar, const QPoint &globalPos) {
    m_text->setText(text);
    setAvatar(avatar);
    showAt(globalPos, QPoint(14, 18));
  }

  void setAvatar(const QImage &avatar) {
    if (avatar.isNull()) {
      m_avatar->clear();
      m_avatar->hide();
      return;
    }
    // Three text rows tall: the two lines of the hint plus a little breathing
    // room, while staying a square so the rounded corners read as a thumbnail.
    const int side = std::max(24, m_text->fontMetrics().lineSpacing() * 3);
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmap(qRound(side * dpr), qRound(side * dpr));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    CoverThumbs::drawRoundedImage(
        &painter, QRect(0, 0, side, side), avatar, side / 6.0, false,
        CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface));
    painter.end();
    m_avatar->setPixmap(pixmap);
    m_avatar->setFixedSize(side, side);
    m_avatar->show();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    CommonUi::paintPopoverFrame(this, QColor());
  }

private:
  QLabel *m_avatar = nullptr;
  QLabel *m_text = nullptr;
};

class PlaylistPopover : public CommonUi::HoverPopover {
public:
  explicit PlaylistPopover(QWidget *parent = nullptr) : CommonUi::HoverPopover(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto *content = new QWidget(this);
    CommonUi::makeFlat(content);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(10, 8, 10, 8);
    layout->setSpacing(3);

    m_titleLabel = new QLabel(QStringLiteral("In playlists:"), content);
    CommonUi::setTextStyle(m_titleLabel, CommonUi::TextStyles::Section);
    layout->addWidget(m_titleLabel);

    m_listLabel = new QLabel(content);
    m_listLabel->setTextFormat(Qt::PlainText);
    CommonUi::setTextStyle(m_listLabel,
                           {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Sm});
    layout->addWidget(m_listLabel);

    setContentWidget(content);
  }

  void showPlaylists(const QStringList &playlists, const QPoint &globalPos) {
    m_playlists = playlists;
    m_titleLabel->setText(playlists.size() == 1 ? QStringLiteral("In playlist:")
                                                : QStringLiteral("In playlists:"));
    QStringList lines;
    lines.reserve(playlists.size());
    for (const QString &name : playlists) {
      lines.append(QStringLiteral("• %1").arg(name));
    }
    m_listLabel->setText(lines.join(QLatin1Char('\n')));
    showAt(globalPos, QPoint(14, 14));
  }

  QStringList playlists() const { return m_playlists; }

protected:
  void paintEvent(QPaintEvent *) override {
    CommonUi::paintPopoverFrame(this, QColor());
  }

private:
  QLabel *m_titleLabel = nullptr;
  QLabel *m_listLabel = nullptr;
  QStringList m_playlists;
};
