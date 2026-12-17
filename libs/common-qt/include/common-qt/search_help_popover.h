#pragma once

#include <common-qt/popover_card.h>

class QTextBrowser;

namespace CommonUi {

/// Frameless popover hosting the search syntax an app documents for its own
/// filters. The body is a read-only QTextBrowser, so the examples are
/// selectable: a user can copy a query out of the popover into the search field
/// instead of retyping it.
class SearchHelpPopover : public PopoverCard {
  Q_OBJECT
public:
  explicit SearchHelpPopover(QWidget *parent = nullptr);

  /// Replaces the popover body. Theme tokens (`@muted`, …) are expanded here.
  void setHtml(const QString &html);

  /// Shows the popover just below `anchor`, kept on the anchor's screen.
  void showBelow(QWidget *anchor);

  /// Exposed for tests.
  QTextBrowser *browser() const { return m_browser; }

private:
  QTextBrowser *m_browser = nullptr;
};

}