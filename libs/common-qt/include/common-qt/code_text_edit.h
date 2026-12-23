#pragma once

#include <QPlainTextEdit>

class QEvent;
class QKeyEvent;
class QPaintEvent;
class QResizeEvent;
class QShowEvent;

namespace CommonUi {

class FindBar;

/// Read-only or editable code text view with a left line-number gutter
/// rendered in small, grayed-out theme text.
///
/// The editor owns its find popup: Ctrl+F while it (or the popup) has focus
/// opens a floating FindBar over the view. The key is claimed in event() as a
/// ShortcutOverride and handled in keyPressEvent, so the answer never depends on
/// which window shortcut happens to compete with it: focus inside the editor
/// always wins, and a window shortcut still gets Ctrl+F everywhere else.
class CodeTextEdit : public QPlainTextEdit {
  Q_OBJECT
  Q_PROPERTY(bool whitespaceVisible READ whitespaceVisible WRITE setWhitespaceVisible)
public:
  explicit CodeTextEdit(QWidget *parent = nullptr);

  int lineNumberAreaWidth() const;
  QWidget *lineNumberArea() const;

  /// Shows or hides the left line-number gutter. Visible by default.
  void setLineNumbersVisible(bool visible);
  bool lineNumbersVisible() const { return m_lineNumbersVisible; }

  /// Shows spaces as dots and tabs as arrows without changing the document.
  /// Hidden by default.
  void setWhitespaceVisible(bool visible);
  bool whitespaceVisible() const { return m_whitespaceVisible; }

  /// The floating find bar, created on first use; never null after this call.
  FindBar *findBar();
  /// Shows (and focuses) the find bar over this editor.
  void showFindBar();
  /// Hides the find bar without moving focus.
  void hideFindBar();

protected:
  bool event(QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void changeEvent(QEvent *event) override;

private:
  class LineNumberArea;

  QFont lineNumberFont() const;
  void updateLineNumberAreaWidth(int newBlockCount);
  void updateLineNumberAreaGeometry();
  void updateLineNumberArea(const QRect &rect, int dy);
  void paintLineNumbers(QPaintEvent *event);

  LineNumberArea *m_lineNumberArea = nullptr;
  FindBar *m_findBar = nullptr;
  bool m_lineNumbersVisible = true;
  bool m_whitespaceVisible = false;
};

}
