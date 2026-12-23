#pragma once

#include <QWidget>

// Tab showcasing editor and syntax-highlighting components.

namespace CommonUi {
class CodeTextEdit;
class SyntaxHighlighter;
} // namespace CommonUi

class QComboBox;
class QLabel;

class EditorSyntaxTab : public QWidget {
  Q_OBJECT
public:
  explicit EditorSyntaxTab(QWidget *parent = nullptr);

signals:
  void statusMessage(const QString &message, bool isError = false);

private slots:
  void onLanguageChanged(const QString &language);
  void updateDocumentStatistics();

private:
  void setupUi();

  QComboBox *m_syntaxLangCombo = nullptr;
  CommonUi::CodeTextEdit *m_codeEditor = nullptr;
  QLabel *m_docStatsLabel = nullptr;
  CommonUi::SyntaxHighlighter *m_syntaxHighlighter = nullptr;
};
