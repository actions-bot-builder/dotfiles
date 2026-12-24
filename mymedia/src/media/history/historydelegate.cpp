#include "media/history/historydelegate.h"
#include "media/history/historymodel.h"
#include "app/styles.h"
#include <common-qt/thumbnail_manager.h>
#include <common-qt/widgets.h>

static void splitExistingDirectory(const QString &directory, QString &existingPrefix,
                                   QString &remainingSuffix) {
  if (directory.isEmpty()) {
    existingPrefix.clear();
    remainingSuffix.clear();
    return;
  }
  if (QFileInfo::exists(directory) && QFileInfo(directory).isDir()) {
    existingPrefix = directory;
    remainingSuffix.clear();
    return;
  }

  QDir dir(directory);
  while (!dir.exists() && !dir.isRoot()) {
    if (!dir.cdUp()) {
      break;
    }
  }

  if (!dir.exists()) {
    existingPrefix.clear();
    remainingSuffix = directory;
    return;
  }

  QString existingPath = QDir::cleanPath(dir.absolutePath());
  if (!existingPath.endsWith('/')) {
    existingPath += '/';
  }

  QString cleanDir = QDir::cleanPath(directory);
  if (!cleanDir.endsWith('/')) {
    cleanDir += '/';
  }

  if (cleanDir.startsWith(existingPath)) {
    existingPrefix = existingPath;
    remainingSuffix = cleanDir.mid(existingPath.length());
    if (remainingSuffix.endsWith('/')) {
      remainingSuffix.chop(1);
    }
  } else {
    existingPrefix.clear();
    remainingSuffix = directory;
  }
}

HistoryItemDelegate::HistoryItemDelegate(ThumbnailManager *thumbMgr, QObject *parent)
    : CommonUi::StandardListItemDelegate(parent), m_thumbMgr(thumbMgr) {}

CommonUi::StandardListItemOptions
HistoryItemDelegate::extractOptions(const QStyleOptionViewItem &option,
                                    const QModelIndex &index) const {
  auto options = baseOptions(option, index);
  const bool hasFocus =
      option.widget && (option.widget->hasFocus() || (option.widget->parentWidget() &&
                                                      option.widget->parentWidget()->hasFocus()));
  const bool exists = index.data(HistoryModel::ExistsRole).toBool();
  const bool isIncomplete = index.data(HistoryModel::IsIncompleteRole).toBool();
  const QString filePath = index.data(HistoryModel::PathRole).toString();

  const bool isTorrent = index.data(HistoryModel::IsTorrentRole).toBool();
  options.thumbnail = m_thumbMgr && !isTorrent ? m_thumbMgr->getThumbnail(filePath) : QPixmap();
  options.thumbnailSize = QSize(64, 40);
  options.placeholderText =
      isTorrent ? "TOR" : (exists ? (isIncomplete ? "DL" : "MPV") : "MISS");
  options.height = 48;
  options.titlePointSize = 8;
  options.subtitlePointSize = 7;
  options.subtitleOnSecondLine = true;
  options.isSelected = (option.state & QStyle::State_Selected) && hasFocus;
  options.isError = isIncomplete;
  options.subtitleElideMiddle = true;
  if (!exists) {
    options.titleColor = themeColor(ColorRole::DimText);
    options.subtitleColor = themeColor(ColorRole::Border);
  } else if (isIncomplete) {
    options.titleColor = CommonUi::themeColor(CommonUi::ColorRole::Orange);
    options.subtitleColor =
        options.isSelected ? themeColor(ColorRole::DimText) : themeColor(ColorRole::Border);
  } else {
    options.titleColor = themeColor(ColorRole::PrimaryText);
    options.subtitleColor =
        options.isSelected ? themeColor(ColorRole::AccentHover) : themeColor(ColorRole::Accent);
  }
  return options;
}

void HistoryItemDelegate::paintSubtitle(QPainter *painter, const QRect &rect, const QFont &font,
                                        const CommonUi::StandardListItemOptions &options,
                                        const QModelIndex &index) const {
  const bool exists = index.data(HistoryModel::ExistsRole).toBool();
  const QString directory = options.subtitle;
  QString existingPrefix;
  QString remainingSuffix;
  if (exists) {
    existingPrefix = directory;
  } else {
    splitExistingDirectory(directory, existingPrefix, remainingSuffix);
  }

  const QFontMetrics metrics(font);
  const QString elided = metrics.elidedText(directory, Qt::ElideMiddle, rect.width());
  const QColor prefixColor =
      options.isSelected ? themeColor(ColorRole::AccentHover) : themeColor(ColorRole::Accent);
  const QColor suffixColor =
      options.isSelected ? themeColor(ColorRole::DimText) : themeColor(ColorRole::Border);
  painter->setFont(font);
  if (remainingSuffix.isEmpty()) {
    CommonUi::Text::drawHighlightedText(painter, rect, Qt::AlignLeft | Qt::AlignVCenter, elided,
                                       options.subtitleHighlightTerms, prefixColor);
    return;
  }
  if (existingPrefix.isEmpty()) {
    CommonUi::Text::drawHighlightedText(painter, rect, Qt::AlignLeft | Qt::AlignVCenter, elided,
                                       options.subtitleHighlightTerms, suffixColor);
    return;
  }

  const int split = qMin(existingPrefix.length(), elided.length());
  const QString prefix = elided.left(split);
  const QString suffix = elided.mid(split);
  const int prefixWidth = metrics.horizontalAdvance(prefix);
  CommonUi::Text::drawHighlightedText(painter,
                                     QRect(rect.left(), rect.top(), prefixWidth, rect.height()),
                                     Qt::AlignLeft | Qt::AlignVCenter, prefix,
                                     options.subtitleHighlightTerms, prefixColor);
  CommonUi::Text::drawHighlightedText(
      painter,
      QRect(rect.left() + prefixWidth, rect.top(), qMax(0, rect.width() - prefixWidth),
            rect.height()),
      Qt::AlignLeft | Qt::AlignVCenter, suffix, options.subtitleHighlightTerms, suffixColor);
}
