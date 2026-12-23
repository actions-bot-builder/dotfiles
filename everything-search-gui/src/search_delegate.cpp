#include "search_delegate.h"
#include <common-qt/widgets.h>
#include <common-qt/ui.h>
#include "search_model.h"

#include <QAbstractItemView>
#include <QCursor>
#include <QGuiApplication>

SearchDelegate::SearchDelegate(QObject *parent) : QStyledItemDelegate(parent) {}

std::optional<QPoint> SearchDelegate::pointerGlobalPosition() const {
  // Offscreen reports a fixed (0, 0) that no pointer event ever delivered here.
  if (QGuiApplication::platformName() == QLatin1String("offscreen")) {
    return std::nullopt;
  }
  return QCursor::pos();
}

bool SearchDelegate::pointerOverRow(const QStyleOptionViewItem &option,
                                    const QModelIndex &index) const {
  const auto *view = qobject_cast<const QAbstractItemView *>(option.widget);
  if (!view) {
    // No view behind the option: the reported state is all there is.
    return option.state & QStyle::State_MouseOver;
  }
  const std::optional<QPoint> global = pointerGlobalPosition();
  if (!global) {
    return false;
  }
  const QPoint position = view->viewport()->mapFromGlobal(*global);
  return view->viewport()->rect().contains(position) &&
         view->indexAt(position).row() == index.row();
}

QSize SearchDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
  QSize size = QStyledItemDelegate::sizeHint(option, index);
  size.setHeight(std::max(size.height(), 22));
  return size;
}

void SearchDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                           const QModelIndex &index) const {
  const auto paintText = [this, painter](const QRect &rect, int alignment, const QString &text,
                                         const QColor &color, const QString &field) {
    if (m_highlighter) {
      m_highlighter->paint(painter, rect, alignment, text, color, field);
    } else {
      painter->setPen(color);
      painter->drawText(rect, alignment, text);
    }
  };

  painter->save();

  const bool isSelected = option.state & QStyle::State_Selected;
  const bool isHovered = pointerOverRow(option, index);
  const bool isDeprioritized = index.data(SearchModel::DeprioritizedRole).toBool();
  const auto kind = static_cast<EsFileKind>(index.data(SearchModel::KindRole).toInt());

  // Row background
  QColor bgColor;
  if (isSelected) {
    bgColor = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  } else if (isHovered) {
    bgColor = CommonUi::themeColor(CommonUi::ColorRole::ElevatedSurface);
  } else {
    bgColor = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  }

  if (kind == ES_KIND_SYMLINK || kind == ES_KIND_SYMLINK_DIR) {
    bgColor = CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Accent),
                                      isSelected ? 0.34 : 0.16);
  } else if (kind == ES_KIND_HARDLINK) {
    bgColor = CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Error),
                                      isSelected ? 0.34 : 0.16);
  } else if (kind == ES_KIND_BROKEN_SYMLINK) {
    bgColor = CommonUi::tintedSurface(CommonUi::themeColor(CommonUi::ColorRole::Warning),
                                      isSelected ? 0.34 : 0.16);
  }

  painter->fillRect(option.rect, bgColor);

  if (index.column() == SearchModel::ColIcon) {
    QVariant iconVal = index.data(Qt::DecorationRole);
    if (iconVal.canConvert<QIcon>()) {
      QIcon icon = iconVal.value<QIcon>();
      const int s = IconSize;
      const QRect r(option.rect.x() + (option.rect.width() - s) / 2,
                    option.rect.y() + (option.rect.height() - s) / 2, s, s);
      icon.paint(painter, r, Qt::AlignCenter);
    }
    painter->restore();
    return;
  }

  QRect textRect = option.rect.adjusted(6, 0, -6, 0);

  // Text color
  QColor textColor;
  if (isDeprioritized) {
    textColor = CommonUi::themeColor(CommonUi::ColorRole::DimText);
  } else if (isSelected) {
    textColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  } else if (index.column() == SearchModel::ColName) {
    textColor = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  } else {
    textColor = CommonUi::themeColor(CommonUi::ColorRole::SecondaryText);
  }

  painter->setPen(textColor);
  QFont font = option.font;
  if (index.column() == SearchModel::ColName && !isDeprioritized) {
    font.setBold(true);
  }
  painter->setFont(font);

  if (index.column() == SearchModel::ColName) {
    const auto status =
        static_cast<EsDolphinStatus>(index.data(SearchModel::DolphinStatusRole).toInt());
    QString glyph;
    QColor glyphColor;
    switch (status) {
    case ES_DOLPHIN_TRACKED:
      glyph = QStringLiteral("✓");
      glyphColor = CommonUi::themeColor(CommonUi::ColorRole::SuccessText);
      break;
    case ES_DOLPHIN_PENDING:
      glyph = QStringLiteral("⟳");
      glyphColor = CommonUi::themeColor(CommonUi::ColorRole::Accent);
      break;
    case ES_DOLPHIN_CONFLICT:
      glyph = QStringLiteral("!");
      glyphColor = CommonUi::themeColor(CommonUi::ColorRole::Error);
      break;
    case ES_DOLPHIN_EXCLUDED:
      glyph = QStringLiteral("−");
      glyphColor = CommonUi::themeColor(CommonUi::ColorRole::DimText);
      break;
    default:
      break;
    }

    const QString text = index.data(Qt::DisplayRole).toString();
    const QFontMetrics fm(font);

    if (!glyph.isEmpty()) {
      QFont glyphFont = font;
      glyphFont.setBold(true);
      const QFontMetrics gfm(glyphFont);
      const int gw = gfm.horizontalAdvance(glyph) + 6;
      QRect gr = textRect;
      gr.setLeft(textRect.right() - gw);

      textRect.setRight(gr.left() - 4);
      paintText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(text, Qt::ElideRight, textRect.width()), textColor,
                QString::fromLatin1(CommonUi::SearchField::Title));

      painter->setFont(glyphFont);
      painter->setPen(glyphColor);
      painter->drawText(gr, Qt::AlignRight | Qt::AlignVCenter, glyph);
    } else {
      paintText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
                fm.elidedText(text, Qt::ElideRight, textRect.width()), textColor,
                QString::fromLatin1(CommonUi::SearchField::Title));
    }
  } else if (index.column() == SearchModel::ColSize) {
    const QString text = index.data(Qt::DisplayRole).toString();
    painter->drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, text);
  } else {
    const QString text = index.data(Qt::DisplayRole).toString();
    const QFontMetrics fm(font);
    paintText(textRect, Qt::AlignLeft | Qt::AlignVCenter,
              fm.elidedText(text, Qt::ElideMiddle, textRect.width()), textColor,
              QString::fromLatin1(CommonUi::SearchField::Subtitle));
  }

  painter->restore();
}
