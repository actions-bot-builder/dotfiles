#pragma once

#include <common-qt/inline_completer.h>
#include <common-qt/search_line_edit.h>

#include <QPair>
#include <QStringList>
#include <QVector>

class QAction;

namespace CommonUi {

class HistoryCompleter;
class SearchHelpPopover;

/// Search input shared by the apps' search bars.
///
/// Grammar prefixes configured with setGrammarPrefixes() are painted as soft
/// green pills, an optional question button opens a help popover built from the
/// app's own documentation, and history autocompletion can be switched on for
/// apps that keep a search history.
class SearchBar : public SearchLineEdit {
  Q_OBJECT
public:
  explicit SearchBar(QWidget *parent = nullptr);
  ~SearchBar() override;

  /// Prefixes (including the trailing colon, e.g. `content:`) painted when they
  /// start a whitespace-delimited token. Empty by default: no highlighting.
  void setGrammarPrefixes(const QStringList &prefixes);
  QStringList grammarPrefixes() const { return m_prefixes; }

  /// Sets the help popover body and shows the question button. Empty `html`
  /// hides the button again.
  void setHelpHtml(const QString &html);
  bool helpVisible() const;

  /// Stored-query suggestions. Off by default; enabling creates a
  /// HistoryCompleter for this field. Its popup stays hidden until asked for.
  void setHistoryCompletionEnabled(bool enabled);
  bool historyCompletionEnabled() const { return m_completer != nullptr; }
  void setHistoryEntries(const QStringList &entries);
  /// Opens the history popup on demand (usual binding: Ctrl+Space).
  void showHistoryCompletions();
  /// Opens the history popup, or closes it when already visible.
  void toggleHistoryCompletions();
  HistoryCompleter *historyCompleter() const { return m_completer; }
  InlineCompleter *inlineCompleter() const { return m_inlineCompleter; }
  QString inlineCompletionSuffix() const {
    return m_inlineCompleter ? m_inlineCompleter->completionSuffix() : QString();
  }

  /// Question action inside the trailing edge of the field. Exposed for tests.
  QAction *helpAction() const { return m_helpAction; }

  /// QString (UTF-16) offsets the pills are drawn at. Exposed for tests.
  QVector<QPair<int, int>> highlightStringSpans() const { return m_spans; }

protected:
  void paintEvent(QPaintEvent *event) override;

private:
  void updateHighlights();
  InlineCompleter::Suggestion inlineSuggestionFor(const QString &text, int cursorPos) const;

  QStringList m_prefixes;
  QStringList m_historyEntries;
  QVector<QPair<int, int>> m_spans;
  QAction *m_helpAction = nullptr;
  SearchHelpPopover *m_helpPopover = nullptr;
  HistoryCompleter *m_completer = nullptr;
  InlineCompleter *m_inlineCompleter = nullptr;
};

}