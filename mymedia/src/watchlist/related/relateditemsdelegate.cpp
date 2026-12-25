#include "watchlist/related/relateditemsdelegate.h"

#include "catalogue/cataloguecontroller.h"
#include "app/styles.h"
#include "watchlist/related/relateditemsmodel.h"

#include <common-qt/design_tokens.h>
#include <common-qt/media_artwork.h>

#include <QFontMetrics>
#include <QPainter>

namespace {

constexpr int kRowMargin = 2;
constexpr int kRowPadding = 8;
constexpr int kPosterWidth = 34;
constexpr int kPosterHeight = 50;
constexpr int kPosterGap = 6;
constexpr int kTextGap = 10;
constexpr int kRowHeight = 58;

void drawPoster(QPainter *painter, const QRect &rect, const QPixmap &poster) {
  CommonUi::MediaArtwork::drawRoundedPixmap(painter, rect, poster,
                                            CommonUi::DesignTokens::List::ArtworkRadius, false,
                                            themeColor(ColorRole::WindowBackground),
                                            themeColor(ColorRole::ArtworkBorder), 1.0);
}

} // namespace

RelatedItemsDelegate::RelatedItemsDelegate(CatalogueController *catalogue, QObject *parent)
    : QStyledItemDelegate(parent), m_catalogue(catalogue) {}

QColor RelatedItemsDelegate::premiereDetailColor(bool aired) {
  return themeColor(aired ? ColorRole::SuccessText : ColorRole::Orange);
}

QSize RelatedItemsDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const {
  return QSize(240, kRowHeight);
}

void RelatedItemsDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                                 const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const QRect cell = option.rect.adjusted(0, kRowMargin, 0, -kRowMargin);
  const bool hovered = (option.state & QStyle::State_MouseOver) != 0;
  CommonUi::paintInsetSurface(painter, QRectF(cell),
                              themeColor(hovered ? ColorRole::ElevatedSurface : ColorRole::Surface), 4);

  const int posterTop = cell.top() + (cell.height() - kPosterHeight) / 2;

  if (index.data(RelatedItemsModel::IsPremiereRole).toBool()) {
    const QString showId = index.data(RelatedItemsModel::SourceIdRole).toString();
    const QPixmap poster = m_catalogue ? m_catalogue->cachedThumbnail(showId) : QPixmap();
    int x = cell.left() + kRowPadding;
    drawPoster(painter, QRect(x, posterTop, kPosterWidth, kPosterHeight), poster);

    x += kPosterWidth + kTextGap;
    const QRect textRect(x, cell.top() + kRowPadding, cell.right() - kRowPadding - x + 1,
                         cell.height() - 2 * kRowPadding);
    if (textRect.width() <= 0 || textRect.height() <= 0) {
      painter->restore();
      return;
    }

    QFont titleFont = option.font;
    titleFont.setBold(true);
    QFont detailFont = option.font;
    if (detailFont.pointSize() > 8) {
      detailFont.setPointSize(detailFont.pointSize() - 1);
    }
    const int titleHeight = textRect.height() / 2;
    const QRect titleRect(textRect.left(), textRect.top(), textRect.width(), titleHeight);
    const QRect detailRect(textRect.left(), textRect.top() + titleHeight, textRect.width(),
                           textRect.height() - titleHeight);

    const QString title = index.data(RelatedItemsModel::SourceTitleRole).toString();
    painter->setFont(titleFont);
    painter->setPen(themeColor(ColorRole::PrimaryText));
    painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(titleFont).elidedText(title, Qt::ElideRight,
                                                         titleRect.width()));

    const QString label = index.data(RelatedItemsModel::PremiereLabelRole).toString();
    painter->setFont(detailFont);
    painter->setPen(
        premiereDetailColor(index.data(RelatedItemsModel::PremiereAiredRole).toBool()));
    painter->drawText(detailRect, Qt::AlignLeft | Qt::AlignVCenter,
                      QFontMetrics(detailFont).elidedText(label, Qt::ElideRight,
                                                          detailRect.width()));
    painter->restore();
    return;
  }

  const QString sourceId = index.data(RelatedItemsModel::SourceIdRole).toString();
  const QString relatedId = index.data(RelatedItemsModel::RelatedIdRole).toString();
  const QPixmap sourcePoster = m_catalogue ? m_catalogue->cachedThumbnail(sourceId) : QPixmap();
  const QPixmap relatedPoster = m_catalogue ? m_catalogue->cachedThumbnail(relatedId) : QPixmap();

  int x = cell.left() + kRowPadding;
  drawPoster(painter, QRect(x, posterTop, kPosterWidth, kPosterHeight), sourcePoster);

  x += kPosterWidth + kPosterGap;
  x += kPosterGap;
  drawPoster(painter, QRect(x, posterTop, kPosterWidth, kPosterHeight), relatedPoster);

  x += kPosterWidth + kTextGap;
  const QRect textRect(x, cell.top() + kRowPadding, cell.right() - kRowPadding - x + 1,
                       cell.height() - 2 * kRowPadding);
  if (textRect.width() <= 0 || textRect.height() <= 0) {
    painter->restore();
    return;
  }

  QFont titleFont = option.font;
  titleFont.setBold(true);
  QFont detailFont = option.font;
  if (detailFont.pointSize() > 8) {
    detailFont.setPointSize(detailFont.pointSize() - 1);
  }

  const int titleHeight = textRect.height() / 2;
  const QRect titleRect(textRect.left(), textRect.top(), textRect.width(), titleHeight);
  const QRect detailRect(textRect.left(), textRect.top() + titleHeight, textRect.width(),
                         textRect.height() - titleHeight);

  const QString sourceTitle = index.data(RelatedItemsModel::SourceTitleRole).toString();
  painter->setFont(titleFont);
  painter->setPen(themeColor(ColorRole::PrimaryText));
  painter->drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(titleFont).elidedText(sourceTitle, Qt::ElideRight,
                                                       titleRect.width()));

  QString detail = index.data(RelatedItemsModel::TitleRole).toString();
  const QString type = index.data(RelatedItemsModel::TypeRole).toString().trimmed();
  if (!type.isEmpty()) {
    detail += QStringLiteral(" · ") + type;
  }
  painter->setFont(detailFont);
  painter->setPen(themeColor(ColorRole::SecondaryText));
  painter->drawText(detailRect, Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(detailFont).elidedText(detail, Qt::ElideRight, detailRect.width()));

  painter->restore();
}
