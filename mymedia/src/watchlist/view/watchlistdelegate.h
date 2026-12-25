#pragma once

#include <common-qt/hover_popover.h>
#include <common-qt/interactive_card_delegate.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/text_popover.h>
#include <common-qt/text_utils.h>
#include <QStringList>
#include <QPersistentModelIndex>
#include <QPointer>
#include <QStyledItemDelegate>

// Delegate painting watchlist item rows.

class CatalogueController;

namespace CommonUi {
class HoverActionController;
}

using NotesPopover = CommonUi::TextPopover;

namespace WatchlistSearchField {
inline constexpr char Notes[] = "notes";
}

class WatchlistDelegate : public CommonUi::InteractiveCardDelegate {
  Q_OBJECT
public:
  enum ButtonType { HoverNone, HoverLocal, HoverNotes, HoverPoster };

  explicit WatchlistDelegate(CatalogueController *catalogue, QObject *parent = nullptr);
  ~WatchlistDelegate() override;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

  bool isButtonFocused() const { return m_buttonFocused; }
  void setButtonFocused(bool focused, const QModelIndex &idx = QModelIndex()) {
    m_buttonFocused = focused;
    m_focusedButtonIndex = idx;
  }

  void setOpenedImdbId(const QString &imdbId) { m_openedImdbId = imdbId; }
  QString openedImdbId() const { return m_openedImdbId; }

  void setShowNotes(bool show) { m_showNotes = show; }
  void setShowOpenButton(bool show) { m_showOpenButton = show; }
  /// Drops the poster click target; the thumbnail itself is still painted.
  void setShowPosterAction(bool show) { m_showPosterAction = show; }
  /// Without painted buttons the card itself is the play target, so a
  /// playable card (local or remote copy) shows the pointing-hand cursor.
  void setHoverCursorForPlayableCards(bool enabled) { m_hoverCursorForPlayable = enabled; }

  /// Terms painted yellow/black when a list item is drawn. The highlighter
  /// keeps them split by field, so a `notes:` term never highlights the title.
  void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter) {
    m_highlighter = highlighter;
  }
  QStringList titleHighlightTerms() const;
  QStringList notesHighlightTerms() const;
  /// When true, cards the rule engine evaluates as "Up to date" are painted
  /// dimmed — used for the latest-watched panel.
  void setDimUpToDate(bool dim) { m_dimUpToDate = dim; }
  bool dimUpToDate() const { return m_dimUpToDate; }

  void hideNotesPopover();

  /// Public so tests and hit-testing callers can locate the painted button;
  /// the base class keeps it protected.
  QVector<CommonUi::CardAction> actionAreas(const QStyleOptionViewItem &option,
                                            const QModelIndex &index) const override;

signals:
  void openLocallyClicked(const QString &folderPath);
  void openRemoteClicked(const QString &imdbId);
  void posterClicked(const QString &imdbId);

protected:
  void hoveredActionChanged(const QModelIndex &index, int actionId, const QPoint &globalPosition,
                            QWidget *viewport) override;
  void cardInteractionCancelled() override;
  bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option,
                   const QModelIndex &index) override;

private:
  bool rowActionVisible(const QStyleOptionViewItem &option, const QModelIndex &index) const;
  void showNotesPopover(const QString &notes, const QPoint &globalPos,
                        QWidget *parentWidget = nullptr);
  void onActionClicked(const QModelIndex &index, int actionId);

  CatalogueController *m_catalogue;
  bool m_showNotes = true;
  bool m_showOpenButton = true;
  bool m_showPosterAction = true;
  bool m_hoverCursorForPlayable = false;
  bool m_buttonFocused = false;
  bool m_dimUpToDate = false;
  const CommonUi::SearchHighlighter *m_highlighter = nullptr;
  QPersistentModelIndex m_focusedButtonIndex;

  mutable QPointer<NotesPopover> m_notesPopover;
  mutable QString m_currentPopoverNotes;
  QString m_openedImdbId;

  CommonUi::HoverActionController *m_notesHover = nullptr;
  QString m_pendingPopoverNotes;
  QPoint m_pendingPopoverPos;
  QPointer<QWidget> m_pendingPopoverParent;
  QPersistentModelIndex m_pendingPopoverIndex;
};
