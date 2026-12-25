#include "watchlist/view/watchlistdelegate.h"
#include <common-qt/ui.h>
#include "catalogue/cataloguecontroller.h"
#include "app/styles.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/design_tokens.h>
#include <common-qt/media_artwork.h>


#include <common-qt/widgets.h>
#include <QAbstractItemView>
#include <QItemSelectionModel>

static const QString s_openButtonText = QStringLiteral("Open");
static constexpr int kOpenButtonIconSize = 14;
static constexpr int kOpenButtonIconGap = 5;

static int calculateOpenButtonWidth(const QFont &baseFont) {
  QFont btnFont = baseFont;
  btnFont.setPointSize(8);
  btnFont.setBold(true);
  QFontMetrics fm(btnFont);
  const int horizontalPadding = 18;
  return kOpenButtonIconSize + kOpenButtonIconGap + fm.horizontalAdvance(s_openButtonText) +
         horizontalPadding;
}

static QRect calculateLocalButtonRect(const QRect &cellRect, const QFont &baseFont) {
  const int btnHeight = 26;
  const int btnWidth = calculateOpenButtonWidth(baseFont);
  const int rightEdge = cellRect.right() - 8;
  return QRect(rightEdge - btnWidth, cellRect.top() + (cellRect.height() - btnHeight) / 2, btnWidth,
               btnHeight);
}

namespace {

constexpr int kTitleNotesGap = 6;

/// Keep the full title readable instead of truncating at 35 chars for inline notes.
QString listDisplayTitle(const QString &title) {
  return title;
}

struct ItemRects {
  QRect cell;
  QRect thumb;
  QRect content;
  QRect title;
  QRect subtitle;
  QRect localButton;
};

const QAbstractItemView *itemViewForOption(const QStyleOptionViewItem &option) {
  if (!option.widget) {
    return nullptr;
  }
  if (auto *view = qobject_cast<const QAbstractItemView *>(option.widget)) {
    return view;
  }
  return qobject_cast<const QAbstractItemView *>(option.widget->parentWidget());
}

/// Single row layout shared by painting and hit-testing so the two agree.
ItemRects computeItemRects(const QStyleOptionViewItem &option, const QModelIndex &index,
                           bool showOpenButton, bool showRowAction) {
  ItemRects rects;
  rects.cell = option.rect.adjusted(2, 2, -2, -2);
  const int thumbWidth = 32;
  const int thumbHeight = 44;
  rects.thumb =
      QRect(rects.cell.left() + 8, rects.cell.top() + (rects.cell.height() - thumbHeight) / 2,
            thumbWidth, thumbHeight);

  int rightEdge = rects.cell.right() - 8;
  const bool hasLocalFolder = !index.data(WatchlistModel::LocalFolderRole).toString().isEmpty();
  const bool hasRemoteFolder =
      !index.data(WatchlistModel::RemoteAvailabilityRole).toString().isEmpty();
  if (showOpenButton && showRowAction && (hasLocalFolder || hasRemoteFolder)) {
    rects.localButton = calculateLocalButtonRect(rects.cell, option.font);
    rightEdge = rects.localButton.left() - 6;
  }

  rects.content = rects.cell;
  rects.content.setLeft(rects.thumb.right() + 8);
  rects.content.setRight(rightEdge - 4);

  rects.title = rects.content;
  rects.title.setHeight(rects.content.height() / 2);

  rects.subtitle = rects.content;
  rects.subtitle.setTop(rects.title.bottom());
  rects.subtitle.setHeight(rects.content.height() - rects.title.height());
  return rects;
}

}
/// Notes share the title line immediately following the title.
static QRect calculateNotesRect(const QStyleOptionViewItem &option, const QModelIndex &index,
                                bool showNotes, bool showRowAction) {
  if (!showNotes) {
    return QRect();
  }
  const QString notes = index.data(WatchlistModel::NotesRole).toString().trimmed();
  if (notes.isEmpty()) {
    return QRect();
  }

  const QRect titleRect = computeItemRects(option, index, true, showRowAction).title;
  const QString displayTitle = listDisplayTitle(index.data(WatchlistModel::TitleRole).toString());

  QFont titleFont = option.font;
  titleFont.setPointSize(10);
  titleFont.setBold(true);
  QFontMetrics fmTitle(titleFont);

  const int drawnTitleWidth = qMin(fmTitle.horizontalAdvance(displayTitle), titleRect.width());
  const int notesLeft = titleRect.left() + drawnTitleWidth + kTitleNotesGap;
  // Only show inline notes when enough width remains after the full title.
  if (notesLeft >= titleRect.right() - 60) {
    return QRect();
  }

  // Cap inline notes so long sentences do not dominate the title line; the
  // hover popover still displays the full note text.
  const int avail = titleRect.right() - notesLeft;
  return QRect(notesLeft, titleRect.top(), qMin(avail, 240), titleRect.height());
}

WatchlistDelegate::WatchlistDelegate(CatalogueController *catalogue, QObject *parent)
    : CommonUi::InteractiveCardDelegate(parent), m_catalogue(catalogue) {
  connect(this, &CommonUi::InteractiveCardDelegate::actionClicked, this,
          &WatchlistDelegate::onActionClicked);
  m_notesHover = new CommonUi::HoverActionController(this);
  m_notesHover->setDelayMs(500);
  m_notesHover->setCallback([this](const QPoint &) {
    if (m_pendingPopoverIndex.isValid() && !m_pendingPopoverNotes.isEmpty()) {
      showNotesPopover(m_pendingPopoverNotes, m_pendingPopoverPos, m_pendingPopoverParent);
    }
  });
}

namespace {
QStringList highlightTermTexts(const CommonUi::HighlightTerms &terms) {
  QStringList texts;
  texts.reserve(terms.size());
  for (const CommonUi::Text::HighlightTerm &term : terms) {
    texts.append(term.text);
  }
  return texts;
}
}
QStringList WatchlistDelegate::titleHighlightTerms() const {
  return m_highlighter ? highlightTermTexts(
                             m_highlighter->termsForField(CommonUi::SearchField::Title))
                       : QStringList();
}

QStringList WatchlistDelegate::notesHighlightTerms() const {
  return m_highlighter ? highlightTermTexts(
                             m_highlighter->termsForField(WatchlistSearchField::Notes))
                       : QStringList();
}

WatchlistDelegate::~WatchlistDelegate() {
  hideNotesPopover();
  if (m_notesPopover) {
    delete m_notesPopover;
    m_notesPopover = nullptr;
  }
}

QSize WatchlistDelegate::sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const {
  return QSize(220, 52);
}

bool WatchlistDelegate::rowActionVisible(const QStyleOptionViewItem &option,
                                         const QModelIndex &index) const {
  if (!m_showOpenButton || !index.isValid()) {
    return false;
  }
  if (index.data(WatchlistModel::LocalFolderRole).toString().isEmpty() &&
      index.data(WatchlistModel::RemoteAvailabilityRole).toString().isEmpty()) {
    return false;
  }
  if (option.state & (QStyle::State_MouseOver | QStyle::State_Selected)) {
    return true;
  }
  if (m_buttonFocused &&
      (!m_focusedButtonIndex.isValid() || m_focusedButtonIndex == index)) {
    return true;
  }
  // Item views call editorEvent with an option that does not carry the row's
  // selection or hover state, so resolve selection from the owning view too.
  const QAbstractItemView *view = itemViewForOption(option);
  return view && view->selectionModel() && view->selectionModel()->isSelected(index);
}

bool WatchlistDelegate::editorEvent(QEvent *event, QAbstractItemModel *model,
                                    const QStyleOptionViewItem &option, const QModelIndex &index) {
  const bool handled = CommonUi::InteractiveCardDelegate::editorEvent(event, model, option, index);
  // The base class only points at painted buttons; cards without buttons need
  // the cursor on the card itself when a click can play them.
  if (event->type() == QEvent::MouseMove && m_hoverCursorForPlayable) {
    auto *viewport = option.widget ? const_cast<QWidget *>(option.widget) : nullptr;
    if (viewport) {
      // Areas (Open button, notes, poster) keep the cursor the base picked.
      const QPoint pos = static_cast<QMouseEvent *>(event)->position().toPoint();
      bool overArea = false;
      for (const CommonUi::CardAction &area : actionAreas(option, index)) {
        if (area.actionId >= 0 && area.rect.contains(pos)) {
          overArea = true;
          break;
        }
      }
      const bool playable =
          !index.data(WatchlistModel::LocalFolderRole).toString().isEmpty() ||
          !index.data(WatchlistModel::RemoteAvailabilityRole).toString().isEmpty();
      if (!overArea) {
        viewport->setCursor(playable ? Qt::PointingHandCursor : Qt::ArrowCursor);
      }
    }
  }
  return handled;
}

void WatchlistDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                              const QModelIndex &index) const {
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);

  const QString imdbId = index.data(WatchlistModel::ImdbIdRole).toString();
  // The opened card uses the focused surface only while it is not selected
  // (the latest-watched pane has no selection). A selected row keeps the
  // selection surface when the list or the whole window loses focus.
  const bool isOpened = !m_openedImdbId.isEmpty() && imdbId == m_openedImdbId;
  const bool isSelected = option.state & QStyle::State_Selected;
  const bool isHovered = (option.state & QStyle::State_MouseOver);
  const bool isDeleted = index.data(WatchlistModel::IsDeletedRole).toBool();
  const bool isIgnored = index.data(WatchlistModel::IsIgnoredRole).toBool();

  const QString title = index.data(WatchlistModel::TitleRole).toString();
  const QString itemType = index.data(WatchlistModel::TypeRole).toString();
  const int priority = index.data(WatchlistModel::PriorityRole).toInt();
  const QString notes = index.data(WatchlistModel::NotesRole).toString().trimmed();
  const bool hasOpenTarget = rowActionVisible(option, index);

  // Up-to-date cards in the latest-watched panel read as de-emphasised, the
  // same way deleted and ignored rows do.
  const bool isUpToDate =
      m_dimUpToDate && index.data(WatchlistModel::UpToDateRole).toBool() && !isDeleted &&
      !isIgnored;
  const bool isDimmed = isDeleted || isIgnored || isUpToDate;

  const ItemRects layout = computeItemRects(option, index, m_showOpenButton, hasOpenTarget);
  const QRect &rect = layout.cell;

  QColor bgColor;

  if (isSelected) {
    bgColor = isDeleted ? themeColor(ColorRole::FocusedSurface) : themeColor(ColorRole::Selection);
  } else if (isOpened) {
    bgColor = isDeleted ? (isHovered ? themeColor(ColorRole::FocusedSurface)
                                     : themeColor(ColorRole::WindowBackground))
                        : themeColor(isHovered ? ColorRole::ElevatedSurface : ColorRole::FocusedSurface);
  } else if (isHovered) {
    bgColor = isDeleted ? themeColor(ColorRole::Surface) : themeColor(ColorRole::ElevatedSurface);
  } else {
    bgColor = themeColor(ColorRole::Surface);
  }

  painter->setBrush(bgColor);
  painter->setPen(Qt::NoPen);
  painter->drawRoundedRect(rect, 4, 4);

  const QColor ruleStripeColor =
      index.data(WatchlistModel::EvaluationStripeColorRole).value<QColor>();
  if (!isDeleted && ruleStripeColor.isValid()) {
    painter->setBrush(ruleStripeColor);
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(QRect(rect.left(), rect.top() + 2, 4, rect.height() - 4), 2, 2);
  }

  const QRect &thumbRect = layout.thumb;

  QPixmap pm = m_catalogue ? m_catalogue->cachedThumbnail(imdbId) : QPixmap();

  if (!pm.isNull()) {
    painter->save();
    if (isDimmed) {
      painter->setOpacity(0.45);
    }
    CommonUi::MediaArtwork::drawRoundedPixmap(
        painter, thumbRect, pm, CommonUi::DesignTokens::List::ArtworkRadius, false,
        QColor(), themeColor(ColorRole::ArtworkBorder), 1.0);
    painter->restore();
  } else {
    painter->setBrush(themeColor(ColorRole::WindowBackground));
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(thumbRect, 2, 2);

    QIcon placeholderIcon;
    if (itemType == "book" || itemType == "novel") {
      placeholderIcon = CommonUi::Icons::book();
    } else if (itemType == "manga") {
      placeholderIcon = CommonUi::Icons::manga();
    } else if (itemType == "game") {
      placeholderIcon = CommonUi::Icons::game();
    } else if (itemType == "tv" || itemType == "movie") {
      placeholderIcon = CommonUi::Icons::video();
    }

    if (!placeholderIcon.isNull()) {
      const int side = qBound(12, qMin(thumbRect.width(), thumbRect.height()) - 10, 28);
      const QRect iconRect(thumbRect.center().x() - side / 2, thumbRect.center().y() - side / 2,
                           side, side);
      painter->save();
      painter->setOpacity(isDimmed ? 0.45 : 1.0);
      placeholderIcon.paint(painter, iconRect, Qt::AlignCenter);
      painter->restore();
    } else {
      QFont f = option.font;
      f.setPointSize(7);
      painter->setFont(f);
      painter->setPen((isDimmed) ? themeColor(ColorRole::Border)
                                               : themeColor(ColorRole::SecondaryText));
      painter->drawText(thumbRect, Qt::AlignCenter, QStringLiteral("IMDb"));
    }
  }

  const QRect &localBtnRect = layout.localButton;

  QFont titleFont = option.font;
  titleFont.setPointSize(10);
  titleFont.setBold(true);

  QFont subFont = option.font;
  subFont.setPointSize(8);

  const QRect &titleRect = layout.title;
  const QRect &subRect = layout.subtitle;

  painter->setFont(titleFont);
  if (isDimmed) {
    painter->setPen(isSelected || isOpened ? themeColor(ColorRole::SecondaryText)
                                           : themeColor(ColorRole::DimText));
  } else {
    painter->setPen(priority == 0 ? themeColor(ColorRole::SuccessText)
                                  : themeColor(ColorRole::PrimaryText));
  }

  QFontMetrics fmTitle(titleFont);
  const QString displayTitle = listDisplayTitle(title);

  // The collection a book was filed into sits right of its title, so a run of
  // books reads as one series at a glance.
  const QString collection = index.data(WatchlistModel::CollectionRole).toString();
  QFont pillFont = option.font;
  pillFont.setPointSize(7);
  pillFont.setBold(true);
  const QFontMetrics fmPill(pillFont);
  const int pillHeight = fmPill.height() + 2;
  const int pillPadX = 5;
  QString pillLabel;
  int pillWidth = 0;
  if (!collection.isEmpty()) {
    pillLabel =
        fmPill.elidedText(collection, Qt::ElideRight, qMax(40, titleRect.width() / 3));
    pillWidth = fmPill.horizontalAdvance(pillLabel) + pillPadX * 2;
  }
  const int pillGap = pillWidth > 0 ? 6 : 0;

  const QString elidedTitle = fmTitle.elidedText(
      displayTitle, Qt::ElideRight, qMax(0, titleRect.width() - pillWidth - pillGap));
  if (m_highlighter) {
    m_highlighter->paint(painter, titleRect, Qt::AlignLeft | Qt::AlignVCenter, elidedTitle,
                         painter->pen().color(), CommonUi::SearchField::Title);
  } else {
    CommonUi::Text::drawHighlightedText(painter, titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                                        elidedTitle, CommonUi::HighlightTerms{},
                                        painter->pen().color());
  }

  if (pillWidth > 0) {
    const QRect pillRect(titleRect.left() + fmTitle.horizontalAdvance(elidedTitle) + pillGap,
                         titleRect.center().y() - pillHeight / 2 + 1, pillWidth, pillHeight);
    if (pillRect.right() <= titleRect.right()) {
      CommonUi::paintCardBadge(
          painter, pillRect, pillFont, pillLabel,
          themeColor(ColorRole::FocusedSurface),
          isDimmed ? themeColor(ColorRole::Border) : themeColor(ColorRole::AccentHover),
          isDimmed ? themeColor(ColorRole::DimText) : themeColor(ColorRole::AccentText));
      painter->setFont(titleFont);
    }
  }

  const QString blueSubtitle = index.data(WatchlistModel::EvaluationSubtitleRole).toString();
  const QString extraBadgeText = index.data(WatchlistModel::EvaluationBadgeRole).toString();
  const QColor ruleBadgeColor =
      index.data(WatchlistModel::EvaluationBadgeColorRole).value<QColor>();
  const QString remoteAvail = index.data(WatchlistModel::RemoteAvailabilityRole).toString();

  painter->setFont(subFont);
  QFontMetrics fmSub(subFont);

  const int maxSubRight = subRect.right();

  // REGRESSION GUARD: Older saved watchlist_rules.json files may repeat the
  // badge word in subtitle_template (e.g. "Backlog  BACKLOG", "Ignored  IGNORED").
  // Keep only the colored badge when the two match case-insensitively.
  const bool subtitleDuplicatesBadge =
      !extraBadgeText.isEmpty() &&
      extraBadgeText.compare(blueSubtitle, Qt::CaseInsensitive) == 0;
  const QString shownSubtitle = subtitleDuplicatesBadge ? QString() : blueSubtitle;

  int currentBadgeLeft = subRect.left();
  if (!shownSubtitle.isEmpty()) {
    const QColor blueColor = (isDimmed)
                                 ? themeColor(ColorRole::DimText)
                                 : ((isSelected || isOpened) ? themeColor(ColorRole::AccentText)
                                                             : themeColor(ColorRole::Accent));
    painter->setPen(blueColor);

    const int blueTextWidth = fmSub.horizontalAdvance(shownSubtitle);
    const int blueWidth = blueTextWidth + 8;
    QRect blueRect = subRect;
    blueRect.setWidth(std::min(blueWidth, std::max(0, maxSubRight - subRect.left())));

    painter->drawText(blueRect, Qt::AlignLeft | Qt::AlignVCenter,
                      fmSub.elidedText(shownSubtitle, Qt::ElideRight, blueRect.width()));
    currentBadgeLeft = blueRect.left() + blueTextWidth + 8;
  }

  if (!extraBadgeText.isEmpty()) {
    QRect badgeRect = subRect;
    badgeRect.setLeft(currentBadgeLeft);

    if (badgeRect.left() < maxSubRight - 10) {
      // Quiet routine WATCHING badges so exception states (AIRING, NEW SEASON,
      // BACKLOG) stand out immediately during scanning.
      const bool quietBadge =
          extraBadgeText.compare(QLatin1String("WATCHING"), Qt::CaseInsensitive) == 0;
      QFont badgeFont = subFont;
      badgeFont.setBold(!quietBadge);
      painter->setFont(badgeFont);

      QColor extraBadgeColor = quietBadge
                                   ? (isDimmed ? themeColor(ColorRole::DimText)
                                               : themeColor(ColorRole::SecondaryText))
                                   : (ruleBadgeColor.isValid()
                                          ? ruleBadgeColor
                                          : ((isSelected || isOpened)
                                                 ? themeColor(ColorRole::AccentText)
                                                 : themeColor(ColorRole::Accent)));
      painter->setPen(extraBadgeColor);
      QFontMetrics fmBadge(badgeFont);
      const int badgeWidth = fmBadge.horizontalAdvance(extraBadgeText) + 6;
      badgeRect.setWidth(std::min(badgeWidth, maxSubRight - badgeRect.left()));

      painter->drawText(badgeRect, Qt::AlignLeft | Qt::AlignVCenter,
                        fmBadge.elidedText(extraBadgeText, Qt::ElideRight, badgeRect.width()));
      currentBadgeLeft = badgeRect.left() + badgeWidth + 8;
    }
  }

  if (!remoteAvail.isEmpty()) {
    QRect remoteBadgeRect = subRect;
    remoteBadgeRect.setLeft(currentBadgeLeft);

    if (remoteBadgeRect.left() < maxSubRight - 10) {
      QFont badgeFont = subFont;
      badgeFont.setBold(true);
      painter->setFont(badgeFont);

      const QVariant customColorVar = index.data(WatchlistModel::RemoteAvailabilityColorRole);
      QColor remoteBadgeColor = customColorVar.isValid()
                                    ? customColorVar.value<QColor>()
                                    : CommonUi::themeColor(CommonUi::ColorRole::Teal);
      painter->setPen(remoteBadgeColor);
      QFontMetrics fmBadge(badgeFont);
      const int badgeWidth = fmBadge.horizontalAdvance(remoteAvail) + 6;
      remoteBadgeRect.setWidth(std::min(badgeWidth, maxSubRight - remoteBadgeRect.left()));

      painter->drawText(remoteBadgeRect, Qt::AlignLeft | Qt::AlignVCenter,
                        fmBadge.elidedText(remoteAvail, Qt::ElideRight, remoteBadgeRect.width()));
    }
  }

  const QRect notesRect = calculateNotesRect(option, index, m_showNotes, hasOpenTarget);
  if (notesRect.isValid() && !notes.isEmpty()) {
    QString singleLineNotes = "— " + notes;
    singleLineNotes.replace('\n', " ");
    singleLineNotes.replace('\r', "");
    while (singleLineNotes.contains("  ")) {
      singleLineNotes.replace("  ", " ");
    }

    QFont notesFont = subFont;
    notesFont.setItalic(true);
    painter->setFont(notesFont);
    painter->setPen((isDimmed)
                        ? themeColor(ColorRole::DimText)
                        : ((isSelected || isOpened) ? themeColor(ColorRole::SecondaryText)
                                                    : themeColor(ColorRole::DimText)));
    QFontMetrics fmNotes(notesFont);
    const QString elidedNotes =
        fmNotes.elidedText(singleLineNotes, Qt::ElideRight, notesRect.width());
    if (m_highlighter) {
      m_highlighter->paint(painter, notesRect, Qt::AlignLeft | Qt::AlignVCenter, elidedNotes,
                           painter->pen().color(), WatchlistSearchField::Notes);
    } else {
      CommonUi::Text::drawHighlightedText(painter, notesRect, Qt::AlignLeft | Qt::AlignVCenter,
                                          elidedNotes, CommonUi::HighlightTerms{},
                                          painter->pen().color());
    }
  }

  if (hasOpenTarget) {
    const bool btnHovered = (hoveredIndex() == index && hoveredActionId() == HoverLocal);
    const bool btnFocused = (m_buttonFocused && m_focusedButtonIndex == index);

    const QColor btnBg = btnFocused ? themeColor(ColorRole::SelectionHover)
                                    : (btnHovered ? themeColor(ColorRole::Selection)
                                                  : themeColor(ColorRole::FocusedSurface));

    painter->setBrush(btnBg);
    painter->setPen(Qt::NoPen);
    painter->drawRoundedRect(localBtnRect, 4, 4);

    QFont btnFont = option.font;
    btnFont.setPointSize(8);
    btnFont.setBold(true);
    painter->setFont(btnFont);
    painter->setPen((btnFocused || btnHovered) ? themeColor(ColorRole::PrimaryText)
                                               : themeColor(ColorRole::AccentText));

    const QFontMetrics fmBtn(btnFont);
    const int contentWidth =
        kOpenButtonIconSize + kOpenButtonIconGap + fmBtn.horizontalAdvance(s_openButtonText);
    const QRect contentRect(localBtnRect.center().x() - contentWidth / 2, localBtnRect.top(),
                            contentWidth, localBtnRect.height());
    const QRect iconRect(contentRect.left(), localBtnRect.center().y() - kOpenButtonIconSize / 2,
                         kOpenButtonIconSize, kOpenButtonIconSize);
    painter->save();
    CommonUi::Icons::openFolder().paint(painter, iconRect, Qt::AlignCenter);
    painter->restore();
    const int textLeft = iconRect.right() + 1 + kOpenButtonIconGap;
    const QRect textRect(textLeft, localBtnRect.top(), localBtnRect.right() - textLeft + 1,
                         localBtnRect.height());
    painter->drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter, s_openButtonText);
  }

  painter->restore();
}

void WatchlistDelegate::showNotesPopover(const QString &notes, const QPoint &globalPos,
                                         QWidget *parentWidget) {
  if (!m_notesPopover) {
    QWidget *owner = nullptr;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM") ||
        qgetenv("QT_QPA_PLATFORM") != "offscreen") {
      owner = parentWidget ? parentWidget->window() : qobject_cast<QWidget *>(parent());
    }
    m_notesPopover = new NotesPopover(owner);
  }
  if (m_currentPopoverNotes != notes || !m_notesPopover->isVisible()) {
    m_currentPopoverNotes = notes;
    m_notesPopover->showNotes(notes, globalPos);
  }
}

void WatchlistDelegate::hideNotesPopover() {
  if (m_notesHover) {
    m_notesHover->cancel();
  }
  m_pendingPopoverNotes.clear();
  m_pendingPopoverIndex = QPersistentModelIndex();
  if (m_notesPopover && m_notesPopover->isVisible()) {
    m_notesPopover->hide();
    m_currentPopoverNotes.clear();
  }
}

QVector<CommonUi::CardAction> WatchlistDelegate::actionAreas(const QStyleOptionViewItem &option,
                                                             const QModelIndex &index) const {
  QVector<CommonUi::CardAction> areas;
  if (!index.isValid()) {
    return areas;
  }

  const bool showRowAction = rowActionVisible(option, index);
  const ItemRects rects = computeItemRects(option, index, m_showOpenButton, showRowAction);

  // Order is priority: earlier areas win where they overlap.
  if (showRowAction) {
    areas.append({rects.localButton, HoverLocal, {}, Qt::PointingHandCursor});
  }

  if (m_showNotes) {
    const QString notes = index.data(WatchlistModel::NotesRole).toString().trimmed();
    const QRect notesRect = calculateNotesRect(option, index, true, showRowAction);
    if (!notes.isEmpty() && notesRect.isValid()) {
      areas.append({notesRect, HoverNotes, {}, Qt::PointingHandCursor});
    }
  }

  if (m_showPosterAction) {
    areas.append({rects.thumb, HoverPoster, {}, Qt::PointingHandCursor});
  }
  return areas;
}

void WatchlistDelegate::hoveredActionChanged(const QModelIndex &index, int actionId,
                                             const QPoint &globalPosition, QWidget *viewport) {
  const QString notes = (m_showNotes && index.isValid())
                            ? index.data(WatchlistModel::NotesRole).toString().trimmed()
                            : QString();

  if (actionId == HoverNotes && !notes.isEmpty()) {
    if (m_notesPopover && m_notesPopover->isVisible() && m_currentPopoverNotes == notes) {
      return;
    }
    if (m_pendingPopoverIndex != index || m_pendingPopoverNotes != notes) {
      m_pendingPopoverNotes = notes;
      m_pendingPopoverPos = globalPosition;
      m_pendingPopoverParent = viewport;
      m_pendingPopoverIndex = index;
      m_notesHover->start(globalPosition);
    } else {
      m_pendingPopoverPos = globalPosition;
    }
    return;
  }

  if (m_notesHover) {
    m_notesHover->cancel();
  }
  m_pendingPopoverNotes.clear();
  m_pendingPopoverIndex = QPersistentModelIndex();
  hideNotesPopover();
}

void WatchlistDelegate::cardInteractionCancelled() {
  hideNotesPopover();
}

void WatchlistDelegate::onActionClicked(const QModelIndex &index, int actionId) {
  if (!index.isValid()) {
    return;
  }

  if (actionId == HoverLocal) {
    m_buttonFocused = false;
    const QString localPath = index.data(WatchlistModel::LocalFolderRole).toString();
    // Local media takes precedence over a remote copy.
    if (!localPath.isEmpty()) {
      emit openLocallyClicked(localPath);
    } else {
      emit openRemoteClicked(index.data(WatchlistModel::ImdbIdRole).toString());
    }
    return;
  }

  if (actionId == HoverPoster) {
    emit posterClicked(index.data(WatchlistModel::ImdbIdRole).toString());
  }
}
