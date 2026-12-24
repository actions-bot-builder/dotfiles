#include "watchorder/watchordertable.h"
#include <common-qt/ui.h>

#include <common-qt/browser_launcher.h>

#include <common-qt/widgets.h>
#include <common-qt/text_utils.h>
#include <QApplication>
#include <QFontMetrics>
#include <QStyleOptionViewItem>
#include <QTableWidgetItem>


namespace WatchOrderTable {

namespace {

const QIcon &linkIcon() {
  static const QIcon icon = CommonUi::Icons::link();
  return icon;
}

class SeasonTagDelegate : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    const QString tag = index.data(kSeasonTagRole).toString();
    if (tag.isEmpty()) {
      QStyledItemDelegate::paint(painter, option, index);
      return;
    }

    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    QStyle *style = opt.widget ? opt.widget->style() : QApplication::style();
    const QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, opt.widget);

    const QString suffix = QStringLiteral(" ") + tag;
    const QFontMetrics metrics(opt.font);
    const int suffixWidth = metrics.horizontalAdvance(suffix);
    // The tag is never elided: the title gives up its room first.
    const QString title = suffixWidth < textRect.width()
                              ? CommonUi::Text::elideRight(opt.text, opt.font,
                                                           textRect.width() - suffixWidth)
                              : opt.text;
    opt.text = title;
    // The title is already elided to leave room for the season tag. Letting
    // Qt elide it again can drop a whole final word and move the dots left.
    opt.textElideMode = Qt::ElideNone;
    style->drawControl(QStyle::CE_ItemViewItem, &opt, painter, opt.widget);

    if (suffixWidth >= textRect.width()) {
      return;
    }
    painter->save();
    painter->setFont(opt.font);
    painter->setPen(seasonTagColor());
    const QRect tagRect(textRect.left() + metrics.horizontalAdvance(title), textRect.top(),
                        suffixWidth, textRect.height());
    painter->drawText(tagRect, Qt::AlignLeft | Qt::AlignVCenter, suffix);
    painter->restore();
  }
};

}
QColor seasonTagColor() {
  return CommonUi::themeColor(CommonUi::ColorRole::AccentText);
}

int displaySeason(const WatchOrderStoredEntry &entry) {
  if (entry.section != WatchOrderSection::Main) {
    return 0;
  }
  return entry.season;
}

void configure(CommonUi::TableWidget *table, int titleColumn, int formatColumn, int statusColumn,
               QObject *context, std::function<void(QTableWidgetItem *)> onFormatChanged) {
  table->setEditTriggers(QAbstractItemView::NoEditTriggers);
  CommonUi::commitItemEditorOnOutsideClick(table);
  table->setWordWrap(false);
  table->setHoverRowHighlight(true);
  table->setCellCopyShortcutEnabled(true);
  table->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  table->setContextMenuPolicy(Qt::CustomContextMenu);

  table->setItemDelegateForColumn(titleColumn, new SeasonTagDelegate(table));

  auto *formatDelegate = new CommonUi::ComboBoxDelegate(
      {QStringLiteral("TV"), QStringLiteral("TV_SHORT"), QStringLiteral("MOVIE"),
       QStringLiteral("SPECIAL"), QStringLiteral("OVA"), QStringLiteral("ONA"),
       QStringLiteral("MUSIC"), QStringLiteral("MANGA"), QStringLiteral("NOVEL"),
       QStringLiteral("ONE_SHOT")},
      table);
  formatDelegate->setValueRole(Qt::DisplayRole);
  table->setItemDelegateForColumn(formatColumn, formatDelegate);

  // Type and Status are dropdown cells: the click starts the same in-place
  // editor, and the editor opens its own popup right away.
  CommonUi::openCellEditorOnClick(table, {formatColumn, statusColumn});
  QObject::connect(table, &QTableWidget::cellDoubleClicked, context,
                   [table, titleColumn](int row, int column) {
                     if (column != titleColumn) {
                       return;
                     }
                     if (const auto *item = table->item(row, column)) {
                       const QString url = item->data(Qt::UserRole).toString();
                       if (!url.isEmpty()) {
                         CommonUi::openUrlInBrowser(url);
                       }
                     }
                   });
  QObject::connect(
      table, &QTableWidget::itemChanged, context,
      [formatColumn, onFormatChanged = std::move(onFormatChanged)](QTableWidgetItem *item) {
        if (item && item->column() == formatColumn && onFormatChanged) {
          onFormatChanged(item);
        }
      });
}

QStringList statusActions(bool ignored, bool allowWatchedActions) {
  QStringList actions;
  if (allowWatchedActions) {
    actions.append(QStringLiteral("Watched"));
    actions.append(QStringLiteral("Not watched"));
  }
  actions.append(ignored ? QStringLiteral("Stop ignoring") : QStringLiteral("Ignored"));
  return actions;
}

void configureStatusColumn(CommonUi::TableWidget *table, int statusColumn, int titleColumn,
                           std::function<void(quint64 id, bool watched)> applyWatched,
                           std::function<void(quint64 id, bool ignored)> applyIgnored) {
  auto *delegate = new CommonUi::ComboBoxDelegate(
      [](const QModelIndex &index) { return index.data(kStatusActionsRole).toStringList(); },
      table);
  delegate->setValueRole(Qt::DisplayRole);
  delegate->setSelectionHandler([table, titleColumn, applyWatched = std::move(applyWatched),
                                 applyIgnored = std::move(applyIgnored)](
                                    const QModelIndex &index, const QString &choice) {
    // Applied by the row's entry id, not its position: the table is rebuilt
    // after every mutation, so the row that opened the menu may be gone.
    const QTableWidgetItem *titleItem = table->item(index.row(), titleColumn);
    const quint64 id = titleItem ? titleItem->data(kEntryIdRole).toULongLong() : 0;
    if (id == 0) {
      return;
    }
    if (choice == QLatin1String("Watched")) {
      applyWatched(id, true);
    } else if (choice == QLatin1String("Not watched")) {
      applyWatched(id, false);
    } else if (choice == QLatin1String("Ignored")) {
      applyIgnored(id, true);
    } else if (choice == QLatin1String("Stop ignoring")) {
      applyIgnored(id, false);
    }
  });
  table->setItemDelegateForColumn(statusColumn, delegate);
}

void populateSharedCells(CommonUi::TableWidget *table, int row, const WatchOrderStoredEntry &entry,
                         const WatchOrderRecord &record, const SharedColumns &columns) {
  const AniListAnimeNode &node = entry.node;

  QStringList tooltip;
  if (entry.anchorId > 0) {
    if (const WatchOrderStoredEntry *anchor = record.entryFor(entry.anchorId)) {
      tooltip.append(QStringLiteral("After %1").arg(anchor->node.displayTitle()));
    }
  }
  const int season = displaySeason(entry);
  if (season > 0 && entry.hasSeasonOverride) {
    tooltip.append(QStringLiteral("Season %1 (set manually)").arg(season));
  }
  auto *title = new QTableWidgetItem(node.displayTitle());
  title->setToolTip(tooltip.join(QLatin1Char('\n')));
  title->setData(Qt::UserRole, node.siteUrl);
  title->setData(kEntryIdRole, static_cast<qulonglong>(node.id));
  if (season > 0) {
    title->setData(kSeasonTagRole, QStringLiteral(" [S%1]").arg(season));
  }
  if (!node.siteUrl.isEmpty()) {
    title->setIcon(linkIcon());
  }
  table->setItem(row, columns.title, title);

  auto *format = new QTableWidgetItem(node.format);
  format->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
  table->setItem(row, columns.format, format);
  if (columns.episodes >= 0) {
    table->setItem(
        row, columns.episodes,
        new QTableWidgetItem(node.episodes <= 0 ? QString() : QString::number(node.episodes)));
  }
  table->setItem(row, columns.released, new QTableWidgetItem(node.startDate.left(10)));
}

}
