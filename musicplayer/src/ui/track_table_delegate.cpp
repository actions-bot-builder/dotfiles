#include "track_table.h"

#include "track_table_internal.h"

#include "cover_art.h"
#include "cover_thumbs.h"
#include "track_icons.h"

#include <common-qt/row_selection_delegate.h>
#include <common-qt/ui.h>
#include <common-qt/text_utils.h>
#include <common-qt/widgets.h>

#include "../models/track_model.h"

namespace {

Qt::TextElideMode elideModeForOption(const QStyleOptionViewItem &option) {
  if (option.widget) {
    const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
    if (!view && option.widget->parentWidget()) {
      view = qobject_cast<const QAbstractItemView *>(option.widget->parentWidget());
    }
    if (view) {
      return view->textElideMode();
    }
    const QVariant elideProp = option.widget->property("textElideMode");
    if (elideProp.isValid()) {
      return elideProp.value<Qt::TextElideMode>();
    }
  }
  return option.textElideMode;
}

/// The cell's text cut at the last whole grapheme that fits, or the text itself
/// when it fits. Done when painting, not when building the option: the same
/// option is initialized again by QStyledItemDelegate::paint() and for size
/// hints, where there is no final cell rectangle.
QString elidedCellText(const QStyleOptionViewItem &option) {
  if (option.text.isEmpty() || elideModeForOption(option) != Qt::ElideRight) {
    return option.text;
  }
  QStyle *style = option.widget ? option.widget->style() : QApplication::style();
  const QRect textRect =
      style->subElementRect(QStyle::SE_ItemViewItemText, &option, option.widget);
  return CommonUi::Text::elideRight(option.text, option.font, textRect.width());
}

} // namespace

void paintArtistTargets(QPainter *painter, const QList<ArtistCircleTarget> &targets,
                        CoverThumbs::ArtistStore *avatars, const QFont &font, bool grayscale) {
  if (!painter) {
    return;
  }
  const QColor fallbackFill = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  const QColor textInk = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);

  for (const ArtistCircleTarget &target : targets) {
    if (!target.isAddButton) {
      const QImage avatar = avatars ? avatars->image(target.avatarKey) : QImage();
      const qreal radius = target.rect.width() / 2.0;
      CoverThumbs::drawRoundedImage(painter, target.rect, avatar, radius, grayscale, fallbackFill);
      if (avatar.isNull() && !target.authorName.isEmpty()) {
        painter->save();
        QFont initialFont = font;
        initialFont.setPointSize(target.rect.height() >= 24 ? 9 : 7);
        initialFont.setBold(true);
        painter->setFont(initialFont);
        painter->setPen(textInk);
        painter->drawText(target.rect, Qt::AlignCenter, target.authorName.left(1).toUpper());
        painter->restore();
      }
    } else {
      painter->save();
      painter->setRenderHint(QPainter::Antialiasing, true);
      painter->setBrush(fallbackFill);
      painter->setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 2));
      const QRectF circle = QRectF(target.rect).adjusted(0.5, 0.5, -0.5, -0.5);
      painter->drawEllipse(circle);
      painter->setPen(QPen(textInk, 1.0));
      const qreal cx = circle.center().x();
      const qreal cy = circle.center().y();
      const qreal arm = std::max<qreal>(2.5, circle.width() * 0.24);
      painter->setPen(QPen(textInk, 1.4, Qt::SolidLine, Qt::RoundCap));
      painter->drawLine(QPointF(cx - arm, cy), QPointF(cx + arm, cy));
      painter->drawLine(QPointF(cx, cy - arm), QPointF(cx, cy + arm));
      painter->restore();
    }
  }
}

/// Hint over an artist avatar. A popover rather than a QToolTip because Qt
/// hides a tooltip on its tracked widget's Leave, which the tooltip's own
/// window produces: it vanished while the pointer was still on the avatar.

TrackCellDelegate::TrackCellDelegate(CoverThumbs::Store *coverThumbs,
                                     CoverThumbs::ArtistStore *artistArt, QObject *parent)
    : QStyledItemDelegate(parent), m_coverThumbs(coverThumbs), m_artistArt(artistArt) {}

void TrackCellDelegate::initStyleOption(QStyleOptionViewItem *option,
                                        const QModelIndex &index) const {
  QStyledItemDelegate::initStyleOption(option, index);
  // The base class does not reliably propagate the view's textElideMode.
  // Seeding it here lets the style elide any text paint() does not prepare.
  option->textElideMode = elideModeForOption(*option);
  option->state &= ~QStyle::State_MouseOver;
  option->backgroundBrush = QBrush();
}

void TrackCellDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const {
  QStyleOptionViewItem opt = option;
  initStyleOption(&opt, index);

  const bool isSelected = (opt.state & QStyle::State_Selected);
  const bool isPlaying = index.data(TrackModel::IsPlayingRole).toBool();
  const bool isTrashed = index.data(TrackModel::IsTrashedRole).toBool();

  if (!isSelected) {
    if (index.data(TrackModel::IsPendingTrashRole).toBool()) {
      QColor pending = CommonUi::themeColor(CommonUi::ColorRole::DimText);
      pending.setAlpha(45);
      painter->fillRect(opt.rect, pending);
    } else if (isPlaying && !isTrashed) {
      QColor playing = CommonUi::themeColor(CommonUi::ColorRole::Rose);
      playing.setAlpha(100);
      painter->fillRect(opt.rect, playing);
    }
  } else {
    const QColor fill = (opt.state & QStyle::State_Active)
                            ? CommonUi::themeColor(CommonUi::ColorRole::Selection)
                            : CommonUi::themeColor(CommonUi::ColorRole::InactiveSelection);
    CommonUi::paintItemViewRowBar(painter, opt, index, fill);
  }

  QStyleOptionViewItem cellOpt = opt;
  cellOpt.state &= ~QStyle::State_Selected;
  if (isSelected) {
    const QPalette::ColorGroup group =
        !(opt.state & QStyle::State_Enabled)
            ? QPalette::Disabled
            : ((opt.state & QStyle::State_Active) ? QPalette::Active : QPalette::Inactive);
    const QColor selectedInk = opt.palette.color(group, QPalette::HighlightedText);
    cellOpt.palette.setColor(group, QPalette::Text, selectedInk);
    cellOpt.palette.setColor(group, QPalette::WindowText, selectedInk);
  }

  const int column = index.column();
  if (column != TrackModel::ColPlaylistCheck && column != TrackModel::ColAlbumArt &&
      column != TrackModel::ColArtistCircles) {
    if (!m_highlighter || m_highlighter->terms().isEmpty()) {
      // Draw the cell exactly as the base class would, but with the text already
      // cut to the final cell width so Qt cannot elide it differently.
      QStyleOptionViewItem styled = cellOpt;
      styled.text = elidedCellText(styled);
      styled.textElideMode = Qt::ElideNone;
      QStyle *style = styled.widget ? styled.widget->style() : QApplication::style();
      style->drawControl(QStyle::CE_ItemViewItem, &styled, painter, styled.widget);
      return;
    }

    // Draw the standard background/selection/focus without the text, then
    // paint the text ourselves so matches can carry the highlight box.
    QStyleOptionViewItem background = cellOpt;
    background.text.clear();
    background.icon = QIcon();
    background.features &= ~QStyleOptionViewItem::HasDecoration;
    QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &background, painter, opt.widget);

    const QString text = index.data(Qt::DisplayRole).toString();
    if (text.isEmpty()) {
      return;
    }
    const QRect textRect =
        style->subElementRect(QStyle::SE_ItemViewItemText, &background, opt.widget)
            .adjusted(2, 0, -2, 0);
    if (textRect.isEmpty()) {
      return;
    }
    const QPalette::ColorGroup group =
        !(opt.state & QStyle::State_Enabled)
            ? QPalette::Disabled
            : ((opt.state & QStyle::State_Active) ? QPalette::Active : QPalette::Inactive);
    const QPalette::ColorRole role =
        isSelected ? QPalette::HighlightedText : QPalette::Text;
    painter->setFont(opt.font);
    const QString elided = CommonUi::Text::elideRight(text, opt.font, textRect.width());
    m_highlighter->paint(painter, textRect, opt.displayAlignment, elided,
                         opt.palette.color(group, role));
    return;
  }

  if (index.data(TrackModel::IsPendingTrashRole).toBool()) {
    return;
  }

  if (column == TrackModel::ColPlaylistCheck) {
    if (!index.data(TrackModel::IsInPlaylistRole).toBool()) {
      return;
    }
    const QPixmap mark = TrackIcons::playlistPixmap(
        TrackIcons::kPlaylistIconLogicalSize, painter->device()->devicePixelRatioF());
    if (mark.isNull()) {
      return;
    }
    painter->drawPixmap(centeredSquare(option.rect, TrackIcons::kPlaylistIconLogicalSize), mark);
    return;
  }

  if (column == TrackModel::ColArtistCircles) {
    const QString artistField =
        index.siblingAtColumn(TrackModel::ColArtist).data(Qt::DisplayRole).toString();
    paintArtistTargets(painter,
                       TrackTable::artistTargetsForCell(option.rect, artistField, m_artistLookup),
                       m_artistArt, opt.font, isTrashed);
    return;
  }

  if (!m_coverThumbs) {
    return;
  }

  const CoverThumbs::Row row =
      coverRowFor(index, centeredSquare(option.rect, CoverThumbs::kThumbCellLogicalSize), true);
  m_coverThumbs->draw(painter, row.cell, row.key, isTrashed);
}
