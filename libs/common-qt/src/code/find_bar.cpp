#include "common-qt/find_bar.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QTextEdit>

namespace CommonUi {

namespace {

constexpr int kDebounceMs = 300;
/// A pathological query in a huge file should not freeze the UI; the counter
/// and navigation only need the matches around the cursor anyway.
constexpr int kMaxMatches = 5000;

/// Every match gets the same quiet fill; the one the bar is on gets a brighter
/// fill plus a warning underline, so it stays visible inside the painted set.
/// Both come from the theme, so a palette change reaches the search hits.
QColor matchBackground() {
  QColor color = themeColor(ColorRole::Selection);
  color.setAlpha(110);
  return color;
}

QColor currentMatchBackground() { return themeColor(ColorRole::Accent); }

}
FindBar::FindBar(QWidget *parent) : QWidget(parent) {
  setObjectName(QStringLiteral("findBar"));
  m_debounce.setSingleShot(true);
  m_debounce.setInterval(kDebounceMs);
  connect(&m_debounce, &QTimer::timeout, this, [this]() { runSearch(false); });
  setupUi();
  hide();
}

void FindBar::setupUi() {
  // The bar floats on top of the editor, one step lifted from the surface it
  // covers: a panel in @elevated rather than the default @surface.
  setStyleVariant(this, StyleVariant::Panel);
  setInstanceColors(this, themeColor(ColorRole::ElevatedSurface), themeColor(ColorRole::Border));
  setInstanceRadius(this, qMax(0, currentThemeConfig().cornerRadiusPx - 1));

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(6, 4, 4, 4);
  layout->setSpacing(4);

  m_edit = new QLineEdit(this);
  m_edit->setObjectName(QStringLiteral("findEdit"));
  m_edit->setPlaceholderText(tr("Find"));
  m_edit->setClearButtonEnabled(true);
  m_edit->setFixedWidth(180);
  m_edit->installEventFilter(this);
  connect(m_edit, &QLineEdit::textChanged, this, [this]() { m_debounce.start(); });
  layout->addWidget(m_edit);

  m_counter = new QLabel(this);
  m_counter->setObjectName(QStringLiteral("findCounter"));
  m_counter->setMinimumWidth(52);
  m_counter->setAlignment(Qt::AlignCenter);
  setTextStyle(m_counter, {ColorRole::SecondaryText, FontScale::Xxs});
  layout->addWidget(m_counter);

  const auto makeButton = [this, layout](const QString &text, const QString &name,
                                         const QString &tooltip, auto action) {
    auto *button = new QToolButton(this);
    button->setObjectName(name);
    button->setText(text);
    button->setToolTip(tooltip);
    button->setAutoRaise(true);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    connect(button, &QToolButton::clicked, this, action);
    layout->addWidget(button);
    return button;
  };
  m_previous = makeButton(QStringLiteral("\u25B2"), QStringLiteral("findPrevious"),
                          tr("Previous match (Shift+Enter)"), [this]() { findPrevious(); });
  m_next = makeButton(QStringLiteral("\u25BC"), QStringLiteral("findNext"),
                      tr("Next match (Enter)"), [this]() { findNext(); });
  m_close = makeButton(QStringLiteral("\u2715"), QStringLiteral("findClose"), tr("Close"),
                       [this]() { closeBar(); });
}

void FindBar::setTarget(QPlainTextEdit *target) {
  clearHighlights();
  m_target = target;
  m_matches.clear();
  m_currentIndex = -1;
  updateCounter();
}

bool FindBar::eventFilter(QObject *watched, QEvent *event) {
  if (watched == m_edit && event->type() == QEvent::ShortcutOverride) {
    // Claim both keys while the popup has the keyboard. Ctrl+F belongs to the
    // popup instead of the window's own find shortcut, and accepting Escape
    // here keeps a window-level Escape handler (close the window, clear the
    // search) from taking the press that should only close the popup.
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->matches(QKeySequence::Find) || keyEvent->key() == Qt::Key_Escape) {
      event->accept();
      return true;
    }
  }
  if (watched == m_edit && event->type() == QEvent::KeyPress) {
    auto *keyEvent = static_cast<QKeyEvent *>(event);
    if (keyEvent->matches(QKeySequence::Find)) {
      m_edit->selectAll();
      return true;
    }
    if (keyEvent->key() == Qt::Key_Escape) {
      closeBar();
      return true;
    }
    if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter) {
      if (keyEvent->modifiers() & Qt::ShiftModifier) {
        findPrevious();
      } else {
        findNext();
      }
      return true;
    }
  }
  if (watched == parentWidget() && event->type() == QEvent::Resize) {
    placeInParent();
  }
  return QWidget::eventFilter(watched, event);
}

void FindBar::startSearch() {
  m_debounce.stop();
  if (parentWidget() && !parentWidget()->property("findBarEventsInstalled").toBool()) {
    parentWidget()->installEventFilter(this);
    parentWidget()->setProperty("findBarEventsInstalled", true);
  }
  show();
  placeInParent();
  raise();
  m_edit->setFocus();
  m_edit->selectAll();
  runSearch(true);
}

void FindBar::stopSearch() {
  m_debounce.stop();
  clearHighlights();
  hide();
}

void FindBar::closeBar() {
  stopSearch();
  if (m_target) {
    m_target->setFocus();
  }
}

void FindBar::placeInParent() {
  QWidget *host = parentWidget();
  if (!host) {
    return;
  }
  adjustSize();
  const QSize hint = sizeHint();
  move(qMax(0, host->width() - hint.width() - 8), 8);
}

QString FindBar::searchText() const {
  return m_edit ? m_edit->text() : QString();
}

void FindBar::runSearch(bool keepCurrentIndex) {
  m_matches.clear();
  const QString needle = searchText();
  if (m_target && !needle.isEmpty()) {
    QTextDocument *document = m_target->document();
    QTextCursor cursor(document);
    cursor.movePosition(QTextCursor::Start);
    while (m_matches.size() < kMaxMatches) {
      // No FindCaseSensitively: the search is case-insensitive, like an
      // editor's Ctrl+F, and the match keeps the text's original casing.
      cursor = document->find(needle, cursor);
      if (cursor.isNull() || !cursor.hasSelection()) {
        break;
      }
      m_matches.append(cursor);
      cursor.setPosition(cursor.selectionEnd());
    }
  }

  if (m_matches.isEmpty()) {
    m_currentIndex = -1;
    clearHighlights();
    updateCounter();
    return;
  }

  int index = 0;
  if (keepCurrentIndex && m_currentIndex >= 0) {
    index = qMin(m_currentIndex, m_matches.size() - 1);
  } else if (m_target) {
    // Start at the first match at or after the caret, wrapping to the top.
    const int position = m_target->textCursor().position();
    for (int i = 0; i < m_matches.size(); ++i) {
      if (m_matches.at(i).selectionStart() >= position) {
        index = i;
        break;
      }
    }
  }
  selectMatch(index);
}

void FindBar::selectMatch(int index) {
  if (!m_target || index < 0 || index >= m_matches.size()) {
    return;
  }
  m_currentIndex = index;
  m_target->setTextCursor(m_matches.at(index));
  m_target->ensureCursorVisible();
  applyHighlights();
  updateCounter();
}

void FindBar::applyHighlights() {
  if (!m_target) {
    return;
  }
  QList<QTextEdit::ExtraSelection> selections;
  selections.reserve(m_matches.size());
  for (int i = 0; i < m_matches.size(); ++i) {
    QTextEdit::ExtraSelection selection;
    selection.cursor = m_matches.at(i);
    if (i == m_currentIndex) {
      selection.format.setBackground(currentMatchBackground());
      selection.format.setUnderlineStyle(QTextCharFormat::SingleUnderline);
      selection.format.setUnderlineColor(themeColor(ColorRole::Warning));
    } else {
      selection.format.setBackground(matchBackground());
    }
    selections.append(selection);
  }
  m_target->setExtraSelections(selections);

  // The native selection paints over the extra selections, so the current
  // match's own cursor selection gets the same fill while the bar searches.
  if (!m_paletteOverridden) {
    m_targetPalette = m_target->palette();
    m_paletteOverridden = true;
  }
  QPalette palette = m_target->palette();
  const QColor current = currentMatchBackground();
  palette.setColor(QPalette::Highlight, current);
  palette.setColor(QPalette::HighlightedText, contrastTextColor(current));
  m_target->setPalette(palette);
}

void FindBar::clearHighlights() {
  if (!m_target) {
    return;
  }
  m_target->setExtraSelections({});
  if (m_paletteOverridden) {
    m_target->setPalette(m_targetPalette);
    m_paletteOverridden = false;
  }
}

void FindBar::findNext() {
  if (m_matches.isEmpty()) {
    runSearch(false);
    return;
  }
  selectMatch((m_currentIndex + 1) % m_matches.size());
}

void FindBar::findPrevious() {
  if (m_matches.isEmpty()) {
    runSearch(false);
    return;
  }
  const int count = m_matches.size();
  selectMatch((m_currentIndex - 1 + count) % count);
}

void FindBar::updateCounter() {
  if (!m_counter) {
    return;
  }
  if (searchText().isEmpty()) {
    m_counter->clear();
  } else if (m_matches.isEmpty()) {
    m_counter->setText(tr("No results"));
  } else {
    m_counter->setText(QStringLiteral("%1/%2").arg(m_currentIndex + 1).arg(m_matches.size()));
  }
}

}