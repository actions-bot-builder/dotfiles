#pragma once

#include <QList>
#include <QPalette>
#include <QPointer>
#include <QTextCursor>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QToolButton;

namespace CommonUi {

/// Floating find bar for a text view. Search is case-insensitive and debounced;
/// Enter and the arrow buttons navigate matches, wrapping at the ends. Escape
/// returns focus to the view. CodeTextEdit owns one; other views can create one.

class FindBar : public QWidget {
  Q_OBJECT
public:
  explicit FindBar(QWidget *parent = nullptr);

  /// The view searched by the bar; the bar does not take ownership.
  void setTarget(QPlainTextEdit *target);
  QPlainTextEdit *target() const { return m_target; }

  /// Shows the bar over its parent's top-right corner and focuses the field.
  void startSearch();
  /// Hides the bar without touching the target's focus.
  void stopSearch();
  /// Hides the bar and gives the keyboard back to the searched view.
  void closeBar();

  QString searchText() const;
  int currentMatch() const { return m_currentIndex; }
  int matchCount() const { return m_matches.size(); }

  void findNext();
  void findPrevious();

  /// Moves the bar to the top-right corner of its parent widget.
  void placeInParent();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void setupUi();
  void runSearch(bool keepCurrentIndex);
  void selectMatch(int index);
  void updateCounter();

  void applyHighlights();
  void clearHighlights();

  QLineEdit *m_edit = nullptr;
  QLabel *m_counter = nullptr;
  QToolButton *m_previous = nullptr;
  QToolButton *m_next = nullptr;
  QToolButton *m_close = nullptr;
  QTimer m_debounce;
  QPointer<QPlainTextEdit> m_target;
  QList<QTextCursor> m_matches;
  int m_currentIndex = -1;
  QPalette m_targetPalette;
  bool m_paletteOverridden = false;
};

}
