#pragma once

#include <QCompleter>
#include <QString>
#include <QStringList>

class QEvent;
class QLineEdit;
class QStringListModel;

namespace CommonUi {

/// Suggests values the user has entered before (a search history, for example).
///
/// The caller owns the entries and replaces them through setEntries() when the
/// stored history changes. The popup is hidden by default; Ctrl+Space in the
/// focused field (or showCompletions()/toggleCompletions()) opens it, and it
/// filters as the user keeps typing.
class HistoryCompleter : public QCompleter {
  Q_OBJECT
public:
  explicit HistoryCompleter(QObject *parent = nullptr);
  ~HistoryCompleter() override;

  /// Replaces the suggestions. Empty and duplicate entries are dropped, the
  /// caller's order is preserved, so a newest-first history stays that way.
  void setEntries(const QStringList &entries);
  QStringList entries() const;

  /// Attaches to `edit`. One completer drives one edit. The popup stays
  /// hidden while typing; call showCompletions() or toggleCompletions() (the
  /// Ctrl+Space affordance the bars use) to open it.
  void attachTo(QLineEdit *edit);

  /// Entries filtered by the field's text, or the full history when nothing
  /// matches so the shortcut never opens an empty popup.
  void showCompletions();

  /// Opens the popup, or closes it when already visible. Once open, typing
  /// filters the visible popup and hides it when nothing matches.
  void toggleCompletions();
  bool completionsVisible() const;

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void moveCurrentCompletion(int delta);
  void acceptCurrentCompletion();

  QStringListModel *m_model = nullptr;
  QLineEdit *m_edit = nullptr;
};

}
using CommonUi::HistoryCompleter;
