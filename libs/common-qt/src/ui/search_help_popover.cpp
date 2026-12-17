#include <common-qt/search_help_popover.h>

#include <common-qt/theme.h>

#include <QLabel>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace CommonUi {

namespace {
constexpr int kPopoverWidth = 560;
constexpr int kPopoverHeight = 420;
}
SearchHelpPopover::SearchHelpPopover(QWidget *parent) : PopoverCard(parent) {
  setObjectName(QStringLiteral("searchHelpPopover"));

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(14, 12, 14, 12);
  layout->setSpacing(8);

  m_browser = new QTextBrowser(this);
  m_browser->setObjectName(QStringLiteral("searchHelpBrowser"));
  m_browser->setFrameShape(QFrame::NoFrame);
  m_browser->setOpenExternalLinks(false);
  m_browser->setReadOnly(true);
  // Mouse selection allows copying examples without displaying a caret / text cursor.
  m_browser->setTextInteractionFlags(Qt::TextSelectableByMouse);
  makeFlat(m_browser);
  layout->addWidget(m_browser, 1);

  auto *hint = new QLabel(QStringLiteral("Select any example to copy it · Esc closes"), this);
  setStyleVariant(hint, StyleVariant::Hint);
  layout->addWidget(hint);

  resize(kPopoverWidth, kPopoverHeight);
}

void SearchHelpPopover::setHtml(const QString &html) {
  m_browser->setHtml(themedQss(html));
}

void SearchHelpPopover::showBelow(QWidget *anchor) {
  if (!anchor) {
    return;
  }
  PopoverCard::showBelow(anchor);
  m_browser->setFocus(Qt::PopupFocusReason);
}

}