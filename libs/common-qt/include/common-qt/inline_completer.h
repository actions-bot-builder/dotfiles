#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <functional>

class QEvent;
class QLineEdit;
class QWidget;

namespace CommonUi {

/// Inline ghost-text autocompletion for any QLineEdit (regular or compact).
///
/// Attach to a QLineEdit and supply a custom Provider callback (or a static
/// prefix candidate list). When the cursor is at the end of non-empty text and
/// the provider returns a suggestion, the trailing suffix is painted in the
/// placeholder color at the caret and accepted on Tab or Right Arrow.
/// Read-only, password and no-echo fields never get a suggestion.
class InlineCompleter : public QObject {
  Q_OBJECT
public:
  struct Suggestion {
    QString fullText;
    QString suffix;

    bool isValid() const { return !suffix.isEmpty() && !fullText.isEmpty(); }
  };

  /// Computes a completion for `text` at `cursorPosition`. Returning an invalid
  /// Suggestion clears any active suggestion.
  using Provider = std::function<Suggestion(const QString &text, int cursorPosition)>;

  explicit InlineCompleter(QObject *parent = nullptr);
  ~InlineCompleter() override;

  void attachTo(QLineEdit *edit);
  QLineEdit *lineEdit() const;

  void setProvider(Provider provider);
  /// Convenience provider matching `candidates` by prefix (shortest match
  /// first, then case-insensitive alphabetical).
  void setPrefixCandidates(const QStringList &candidates,
                           Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive);

  QString suggestion() const { return m_suggestion; }
  QString completionSuffix() const { return m_completionSuffix; }
  bool hasSuggestion() const { return !m_completionSuffix.isEmpty(); }

  /// Accepts the suggestion as a separate edit in the line edit's undo history.
  void acceptSuggestion();
  void updateSuggestion();

  /// True while `widget` has an attached InlineCompleter with an active
  /// suggestion, so focus/navigation filters can let Tab accept it first.
  static bool hasActiveSuggestion(const QWidget *widget);

  /// Finds the shortest prefix match in `candidates` (breaking ties
  /// alphabetically) when `prefix` is strictly shorter than the candidate.
  static Suggestion matchPrefixList(const QString &prefix, const QStringList &candidates,
                                    Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive);

signals:
  void suggestionAccepted(const QString &text);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void paintSuffix();

  QPointer<QLineEdit> m_edit;
  Provider m_provider;
  QString m_suggestion;
  QString m_completionSuffix;
  bool m_painting = false;
};

}
