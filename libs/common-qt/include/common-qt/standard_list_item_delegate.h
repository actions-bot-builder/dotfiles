#pragma once

#include <common-qt/card_action.h>
#include <common-qt/search_highlighter.h>

#include <QColor>
#include <QIcon>
#include <QPixmap>
#include <QPersistentModelIndex>
#include <QPoint>
#include <QStyledItemDelegate>
#include <QVector>

class QAbstractItemModel;
class QEvent;

namespace CommonUi {

/// Presentation roles understood by StandardListItemDelegate; apps may keep
/// domain-specific roles alongside.
enum StandardListItemRole {
  SubtitleRole = Qt::UserRole + 1000,
  TrailingTextRole,
  HeaderTrailingTextRole,
  PlaceholderTextRole,
  ThumbnailRole,
  ThumbnailSizeRole,
  LeadingIconRole,
  SwatchRole,
  BackgroundRole,
  BorderRole,
  AccentRole,
  TitleColorRole,
  SubtitleColorRole,
  TrailingColorRole,
  HeightRole,
  TitlePointSizeRole,
  SubtitlePointSizeRole,
  IndentRole,
  SubtitleOnSecondLineRole,
  TitleBoldRole,
  PinnedRole,
  ErrorRole,
  SubtitleElideMiddleRole,
  BorderDashedRole
};

struct StandardListItemOptions {
  QString title;
  QString subtitle;
  QString trailingText;
  QString headerTrailingText;
  QString placeholderText;
  QPixmap thumbnail;
  QSize thumbnailSize;
  QIcon leadingIcon;
  QColor swatch;
  QColor background;
  QColor border;
  QColor accent;
  QColor titleColor;
  QColor subtitleColor;
  QColor trailingColor;
  /// Terms painted yellow/black in each text field; a row is highlighted the
  /// same way in every list that installs a SearchHighlighter.
  HighlightTerms titleHighlightTerms;
  HighlightTerms subtitleHighlightTerms;
  HighlightTerms headerTrailingHighlightTerms;
  HighlightTerms trailingHighlightTerms;
  int height = 48;
  int titlePointSize = 10;
  int subtitlePointSize = 8;
  /// Extra left inset for nested rows (e.g. items expanded under a group row).
  int indent = 0;
  bool subtitleOnSecondLine = false;
  bool titleBold = true;
  bool isSelected = false;
  bool isHovered = false;
  bool isPinned = false;
  bool isError = false;
  bool subtitleElideMiddle = false;
  /// Dotted outline: aggregate row with some children selected (a solid
  /// outline means fully selected).
  bool borderDashed = false;
  /// Hairline around a thumbnail or colour swatch, so artwork keeps an edge
  /// against the row fill instead of floating on it.
  bool artworkOutline = false;
};

class StandardListItemDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit StandardListItemDelegate(QObject *parent = nullptr);

  QSize sizeHint(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override;
  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                        const QModelIndex &index) const override;

  /// Rows paint the highlighter's terms for the standard title/subtitle/
  /// trailing fields. Attach the highlighter to the search field and the view
  /// elsewhere; this only supplies the terms.
  void setSearchHighlighter(const SearchHighlighter *highlighter) {
    m_highlighter = highlighter;
  }
  const SearchHighlighter *searchHighlighter() const { return m_highlighter; }

  /// Clickable regions inside the row (a trailing button, a badge). Hover
  /// tracking, the cursor change and the click dispatch through actionClicked()
  /// are handled here; a subclass only describes the rectangles.
  virtual QVector<CardAction> actionAreas(const QStyleOptionViewItem &option,
                                          const QModelIndex &index) const {
    Q_UNUSED(option);
    Q_UNUSED(index);
    return {};
  }

  int hoveredActionId() const { return m_hoveredAction; }

signals:
  void actionClicked(const QModelIndex &index, int actionId);

protected:
  bool editorEvent(QEvent *event, QAbstractItemModel *model,
                   const QStyleOptionViewItem &option,
                   const QModelIndex &index) override;

  /// Pre-fills an options record from display/tooltip roles, selection and
  /// hover state and any StandardListItemRoles on the index; subclasses set
  /// only application-specific fields.
  StandardListItemOptions baseOptions(const QStyleOptionViewItem &option,
                                     const QModelIndex &index,
                                     int titleRole = Qt::DisplayRole,
                                     int subtitleRole = Qt::ToolTipRole) const;

  virtual StandardListItemOptions
  extractOptions(const QStyleOptionViewItem &option,
                 const QModelIndex &index) const;
  virtual void paintSubtitle(QPainter *painter, const QRect &rect,
                             const QFont &font,
                             const StandardListItemOptions &options,
                             const QModelIndex &index) const;

private:
  CardAction actionAt(const QStyleOptionViewItem &option,
                      const QModelIndex &index, const QPoint &position) const;

  QPersistentModelIndex m_hoveredIndex;
  int m_hoveredAction = -1;
  const SearchHighlighter *m_highlighter = nullptr;
};

}