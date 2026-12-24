#pragma once

#include "watchlist/view/watchlistwidget.h"
#include "watchlist/view/itemdetailswidget.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"

#include <common-qt/button_group.h>
#include <common-qt/deletable_item_controller.h>
#include <common-qt/drag_auto_scroller.h>
#include <common-qt/filter_pill_bar.h>
#include <common-qt/hover_action_controller.h>
#include <common-qt/icons.h>
#include <common-qt/master_detail_view.h>
#include <common-qt/model_utils.h>
#include <common-qt/preview_dialog.h>
#include <common-qt/splitter.h>
#include <common-qt/status_controller.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QSignalBlocker>
#include <QToolTip>

namespace watchlistui_detail {


/// Breeze's menu-indicator blue ignores the app theme; draw it ourselves.
class MenuChevronButton : public QPushButton {
public:
  explicit MenuChevronButton(const QString &text, QWidget *parent = nullptr)
      : QPushButton(text, parent) {
    // The style reserves the caret's strip in its own size hint
    // (QStyleOptionButton::HasMenu), so a stylesheet here only replaced the
    // shared button metrics with QStyleSheetStyle's: the one button in the
    // group that set it was also the one that stood a different height.
  }

protected:
  void paintEvent(QPaintEvent *event) override {
    QPushButton::paintEvent(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // The stylesheet's `color` lands in the palette (disabled included), so the
    // caret is drawn in exactly the label's ink instead of a guessed accent.
    QPen pen(palette().color(QPalette::ButtonText), 1.4);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    painter.setPen(pen);
    const qreal cx = width() - 14.0;
    const qreal cy = height() / 2.0;
    QPainterPath path;
    path.moveTo(cx - 3.5, cy - 1.75);
    path.lineTo(cx, cy + 1.75);
    path.lineTo(cx + 3.5, cy - 1.75);
    painter.drawPath(path);
  }
};

/// The filters the watchlist search understands, shown from the field's help
/// button. HTML is themed by CommonUi::SearchHelpPopover.
inline QString watchlistSearchHelpHtml() {
  return QStringLiteral(R"HTML(
<style>
  body { font-size: @font-sm; }
  h3 { margin: 0 0 6px 0; font-size: @font-base; }
  table { border-spacing: 0 4px; }
  td:first-child { padding-right: 14px; white-space: nowrap; }
  code { font-family: monospace; }
  .hint { color: @muted; }
</style>
<h3>Search filters</h3>
<table>
  <tr><td><code>example series</code></td><td>title only, partial match</td></tr>
  <tr><td><code>title:suba</code></td><td>title only, partial match</td></tr>
  <tr><td><code>notes:later</code></td><td>notes only, partial match</td></tr>
  <tr><td><code>all:later</code></td><td>title, id, creator and notes</td></tr>
  <tr><td><code>related:Nisemonogatari</code></td><td>titles whose watch order lists this entry</td></tr>
  <tr><td><code>title:example series notes:funny</code></td><td>every filter must match</td></tr>
</table>
<p class="hint">Plain words and field filters combine · tag pills filter separately</p>
)HTML");
}

/// Terms painted yellow/black in the list cards, split by the field they came
/// from: plain words, title: and all: reach the title, while notes: and all:
/// reach the note text. related: reads watch-order rows the card does not
/// paint, so it is highlighted nowhere.
inline CommonUi::SearchHighlightSet watchlistHighlightSet(const QString &query) {
  CommonUi::SearchHighlightSet set;
  CommonUi::HighlightTerms titleTerms;
  CommonUi::HighlightTerms notesTerms;
  const auto append = [](CommonUi::HighlightTerms &list, const QString &value) {
    if (value.isEmpty()) {
      return;
    }
    for (const CommonUi::Text::HighlightTerm &term : list) {
      if (term.text == value) {
        return;
      }
    }
    list.append({value, false, {}});
  };
  for (const QString &token : CommonUi::ModelUtils::searchTokens(query)) {
    if (token.startsWith(QStringLiteral("related:"))) {
      continue;
    }
    if (token.startsWith(QStringLiteral("title:"))) {
      append(titleTerms, token.mid(6));
      continue;
    }
    if (token.startsWith(QStringLiteral("notes:"))) {
      append(notesTerms, token.mid(6));
      continue;
    }
    if (token.startsWith(QStringLiteral("all:"))) {
      append(titleTerms, token.mid(4));
      append(notesTerms, token.mid(4));
      continue;
    }
    append(titleTerms, token);
  }
  set.terms = titleTerms;
  set.fields.insert(QString::fromLatin1(CommonUi::SearchField::Title), titleTerms);
  set.fields.insert(QString::fromLatin1(WatchlistSearchField::Notes), notesTerms);
  return set;
}


} // namespace watchlistui_detail
