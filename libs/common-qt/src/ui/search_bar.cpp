#include <common-qt/search_bar.h>

#include <common-qt/design_tokens.h>

#include <common-qt/compact_line_edit.h>
#include <common-qt/history_completer.h>
#include <common-qt/search_help_popover.h>

#include <common-qt/widgets.h>
#include <QPaintEvent>
#include <QStyleOptionFrame>

namespace CommonUi {

namespace {
// A soft wash only: an outline on the prefix made the pill read as a second,
// brighter control inside the field. The fill alone marks the filter without
// competing with the text.
QColor pillFillColor() {
  QColor fill(DesignTokens::Input::SearchPillFillHex);
  fill.setAlpha(DesignTokens::Input::SearchPillFillAlpha);
  return fill;
}
constexpr int kPillRadius = DesignTokens::Input::SearchPillRadius;
constexpr int kPillPadding = DesignTokens::Input::SearchPillPadding;

QIcon helpActionIcon(QWidget *widget) {
  QIcon icon = QIcon::fromTheme(QStringLiteral("help-hint"));
  if (icon.isNull()) {
    icon = QIcon::fromTheme(QStringLiteral("help-about"));
  }
  if (icon.isNull()) {
    icon = widget->style()->standardIcon(QStyle::SP_MessageBoxQuestion);
  }
  return icon;
}
}
SearchBar::SearchBar(QWidget *parent) : SearchLineEdit(parent) {
  m_helpPopover = new SearchHelpPopover(this);
  m_helpAction = addAction(helpActionIcon(this), QLineEdit::TrailingPosition);
  m_helpAction->setObjectName(QStringLiteral("searchHelpAction"));
  m_helpAction->setToolTip(tr("Search syntax and examples"));
  m_helpAction->setVisible(false);
  connect(m_helpAction, &QAction::triggered, this, [this]() { m_helpPopover->showBelow(this); });
  // The help icon lives inside the field, so the field has to hand the pointer
  // back: an action is not a widget and gets no cursor of its own.
  installLineEditActionCursor(this);

  m_inlineCompleter = new InlineCompleter(this);
  m_inlineCompleter->setProvider([this](const QString &text, int cursorPos) {
    return inlineSuggestionFor(text, cursorPos);
  });
  m_inlineCompleter->attachTo(this);

  connect(this, &QLineEdit::textChanged, this, &SearchBar::updateHighlights);

  // Enable the built-in clear button by default for search bars.
  setClearButtonEnabled(true);
}

SearchBar::~SearchBar() = default;

void SearchBar::setGrammarPrefixes(const QStringList &prefixes) {
  if (prefixes == m_prefixes) {
    return;
  }
  m_prefixes = prefixes;
  updateHighlights();
  if (m_inlineCompleter) {
    m_inlineCompleter->updateSuggestion();
  }
}

void SearchBar::setHelpHtml(const QString &html) {
  const bool hasHelp = !html.trimmed().isEmpty();
  m_helpPopover->setHtml(hasHelp ? html : QString());
  m_helpAction->setVisible(hasHelp);
}

bool SearchBar::helpVisible() const {
  return m_helpAction && m_helpAction->isVisible();
}

void SearchBar::setHistoryCompletionEnabled(bool enabled) {
  if (enabled == (m_completer != nullptr)) {
    return;
  }
  if (!enabled) {
    delete m_completer;
    m_completer = nullptr;
    if (m_inlineCompleter) {
      m_inlineCompleter->updateSuggestion();
    }
    return;
  }

  m_completer = new HistoryCompleter(this);
  m_completer->setEntries(m_historyEntries);
  m_completer->attachTo(this);
  if (m_inlineCompleter) {
    m_inlineCompleter->updateSuggestion();
  }
}

void SearchBar::setHistoryEntries(const QStringList &entries) {
  m_historyEntries = entries;
  if (m_completer) {
    m_completer->setEntries(entries);
  }
  if (m_inlineCompleter) {
    m_inlineCompleter->updateSuggestion();
  }
}

void SearchBar::showHistoryCompletions() {
  if (m_completer) {
    m_completer->showCompletions();
  }
}

InlineCompleter::Suggestion SearchBar::inlineSuggestionFor(const QString &text,
                                                           int cursorPos) const {
  if (text.isEmpty() || cursorPos != text.length()) {
    return {};
  }

  if (!m_prefixes.isEmpty()) {
    bool quoted = false;
    bool escaped = false;
    int tokenStart = 0;
    for (int i = 0; i < text.size(); ++i) {
      const QChar ch = text.at(i);
      if (escaped) {
        escaped = false;
      } else if (quoted && ch == QLatin1Char('\\')) {
        escaped = true;
      } else if (ch == QLatin1Char('"')) {
        quoted = !quoted;
      } else if (!quoted && ch.isSpace()) {
        tokenStart = i + 1;
      }
    }
    if (!quoted && tokenStart < text.size()) {
      const QString tail = text.mid(tokenStart);
      if (tail.size() >= 2) {
        const InlineCompleter::Suggestion prefixMatch =
            InlineCompleter::matchPrefixList(tail, m_prefixes, Qt::CaseInsensitive);
        if (prefixMatch.isValid()) {
          return {text.left(tokenStart) + prefixMatch.fullText, prefixMatch.suffix};
        }
      }
    }
  }

  if (m_completer) {
    const QStringList entries = m_completer->entries();
    for (const QString &entry : entries) {
      if (entry.size() > text.size() && entry.startsWith(text, Qt::CaseSensitive)) {
        return {entry, entry.mid(text.size())};
      }
    }
  }

  return {};
}

void SearchBar::toggleHistoryCompletions() {
  if (m_completer) {
    m_completer->toggleCompletions();
  }
}

void SearchBar::updateHighlights() {
  QVector<QPair<int, int>> spans;
  const QString current = text();

  // Prefix offsets are computed on the QString itself, so multi-byte glyphs
  // before the prefix cannot shift the pill.
  int index = 0;
  while (index < current.size()) {
    while (index < current.size() && current.at(index).isSpace()) {
      ++index;
    }
    const int tokenStart = index;
    while (index < current.size() && !current.at(index).isSpace()) {
      ++index;
    }
    if (tokenStart == index) {
      break;
    }
    const QString token = current.mid(tokenStart, index - tokenStart);
    for (const QString &prefix : m_prefixes) {
      if (!prefix.isEmpty() && token.startsWith(prefix, Qt::CaseInsensitive)) {
        spans.append({tokenStart, prefix.size()});
        break;
      }
    }
  }

  if (spans == m_spans) {
    return;
  }
  m_spans = spans;
  update();
}

void SearchBar::paintEvent(QPaintEvent *event) {
  // The base paint fills the field panel and then draws the text, so anything
  // painted before it is covered: the wash has to go on top. It is drawn
  // outside the glyph box (one pixel of padding), which keeps the words fully
  // legible while the green reads clearly on the dark theme.
  SearchLineEdit::paintEvent(event);

  if (m_spans.isEmpty() || text().isEmpty()) {
    return;
  }

  QStyleOptionFrame option;
  initStyleOption(&option);
  const QRect textRect = style()->subElementRect(QStyle::SE_LineEditContents, &option, this);
  if (!textRect.isValid() || textRect.isEmpty()) {
    return;
  }

  const QFontMetrics metrics = fontMetrics();
  const QString current = text();
  const int top = textRect.center().y() - metrics.height() / 2;

  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setClipRect(textRect);
  painter.setPen(Qt::NoPen);
  painter.setBrush(pillFillColor());

  for (const auto &span : m_spans) {
    if (span.first >= current.size() || span.first + span.second > current.size()) {
      continue;
    }

    const int x = textRect.left() + metrics.horizontalAdvance(current.left(span.first));
    const int width = metrics.horizontalAdvance(current.mid(span.first, span.second));
    if (width <= 0) {
      continue;
    }

    const QRect pill(x - kPillPadding, top - kPillPadding, width + 2 * kPillPadding,
                     metrics.height() + 2 * kPillPadding);
    if (!pill.intersects(textRect)) {
      continue;
    }
    painter.drawRoundedRect(pill, kPillRadius, kPillRadius);
  }
}

}