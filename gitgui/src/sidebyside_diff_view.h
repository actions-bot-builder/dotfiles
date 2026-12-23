#pragma once

#include <QWidget>
#include <QString>

class QLabel;
class QSplitter;
class QWidget;

namespace CommonUi {
class CodeTextEdit;
class SyntaxHighlighter;
}

/// Read-only, aligned HEAD and working-tree editors for one repository change.
class SideBySideDiffView : public QWidget {
  Q_OBJECT
public:
  explicit SideBySideDiffView(QWidget *parent = nullptr);

  void setDiff(const QString &rawDiff, const QString &filePath);
  /// Stacked aggregate changes hide per-file chrome and use only enough height
  /// to display every aligned changed line.
  void setStackedPresentation(bool stacked);
  void clear();

  CommonUi::CodeTextEdit *leftEditor() const { return m_leftEditor; }
  CommonUi::CodeTextEdit *rightEditor() const { return m_rightEditor; }
  QString leftText() const;
  QString rightText() const;
  int alignedLineCount() const { return m_alignedLineCount; }

private:
  void clearHighlighters();
  void applyLineHighlighting();

  QLabel *m_title = nullptr;
  QWidget *m_labels = nullptr;
  QLabel *m_leftLabel = nullptr;
  QLabel *m_rightLabel = nullptr;
  QSplitter *m_splitter = nullptr;
  CommonUi::CodeTextEdit *m_leftEditor = nullptr;
  CommonUi::CodeTextEdit *m_rightEditor = nullptr;
  CommonUi::SyntaxHighlighter *m_leftHighlighter = nullptr;
  CommonUi::SyntaxHighlighter *m_rightHighlighter = nullptr;
  QList<int> m_removedRows;
  QList<int> m_addedRows;
  int m_alignedLineCount = 0;
  bool m_stackedPresentation = false;
};
