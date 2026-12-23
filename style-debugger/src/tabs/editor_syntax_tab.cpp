#include "tabs/editor_syntax_tab.h"
#include <common-qt/ui.h>

#include <common-qt/code_text_edit.h>

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
#include <common-qt/syntax_highlighter.h>
#endif

#include <common-qt/widgets.h>

EditorSyntaxTab::EditorSyntaxTab(QWidget *parent) : QWidget(parent) {
  setupUi();
}

void EditorSyntaxTab::setupUi() {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(8, 8, 8, 8);
  layout->setSpacing(8);

  auto *controlRow = new QHBoxLayout();
  controlRow->addWidget(new QLabel(QStringLiteral("Language Definition:"), this));

  m_syntaxLangCombo = new QComboBox(this);
  m_syntaxLangCombo->addItems(
      {QStringLiteral("Markdown"), QStringLiteral("C++"), QStringLiteral("Python"),
       QStringLiteral("JSON"), QStringLiteral("Bash"), QStringLiteral("YAML"),
       QStringLiteral("SQL"), QStringLiteral("CSS"), QStringLiteral("Rust")});
  controlRow->addWidget(m_syntaxLangCombo);

  controlRow->addSpacing(16);
  auto *undoBtn = new CommonUi::SmallButton(QStringLiteral("Undo"), this);
  auto *redoBtn = new CommonUi::SmallButton(QStringLiteral("Redo"), this);
  controlRow->addWidget(undoBtn);
  controlRow->addWidget(redoBtn);

  controlRow->addSpacing(16);
  auto *wrapCheck = new QCheckBox(QStringLiteral("Line Wrap"), this);
  wrapCheck->setChecked(false);
  controlRow->addWidget(wrapCheck);

  controlRow->addSpacing(16);
  controlRow->addWidget(new QLabel(QStringLiteral("Font Size:"), this));
  auto *fontSizeSlider = new QSlider(Qt::Horizontal, this);
  fontSizeSlider->setRange(10, 24);
  fontSizeSlider->setValue(13);
  fontSizeSlider->setFixedWidth(100);
  controlRow->addWidget(fontSizeSlider);

  controlRow->addStretch(1);
  layout->addLayout(controlRow);

  // The shared editor brings every optional affordance with it: line numbers,
  // the Ctrl+F find popup and the themed selection/caret colors.
  m_codeEditor = new CommonUi::CodeTextEdit(this);
  m_codeEditor->setLineNumbersVisible(true);
  m_codeEditor->setLineWrapMode(QPlainTextEdit::NoWrap);
  QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
  font.setPointSize(13);
  m_codeEditor->setFont(font);

  layout->addWidget(m_codeEditor, 1);

  m_docStatsLabel = new QLabel(this);
  CommonUi::setTextStyle(m_docStatsLabel, CommonUi::TextStyles::Caption);
  layout->addWidget(m_docStatsLabel);

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  m_syntaxHighlighter =
      new CommonUi::SyntaxHighlighter(m_codeEditor->document(), QStringLiteral("Markdown"));
#endif

  connect(m_syntaxLangCombo, &QComboBox::currentTextChanged, this,
          &EditorSyntaxTab::onLanguageChanged);
  connect(undoBtn, &QPushButton::clicked, m_codeEditor, &QPlainTextEdit::undo);
  connect(redoBtn, &QPushButton::clicked, m_codeEditor, &QPlainTextEdit::redo);
  connect(wrapCheck, &QCheckBox::toggled, this, [this](bool wrap) {
    m_codeEditor->setLineWrapMode(wrap ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
  });
  connect(fontSizeSlider, &QSlider::valueChanged, this, [this](int sz) {
    QFont f = m_codeEditor->font();
    f.setPointSize(sz);
    m_codeEditor->setFont(f);
  });
  connect(m_codeEditor, &QPlainTextEdit::textChanged, this,
          &EditorSyntaxTab::updateDocumentStatistics);

  onLanguageChanged(QStringLiteral("Markdown"));
}

void EditorSyntaxTab::onLanguageChanged(const QString &language) {
  QString sample;
  if (language == QStringLiteral("Markdown")) {
    sample = QStringLiteral("# Style Debugger Markdown Showcase\n\n"
                            "Highlighted dynamically via `CommonUi::SyntaxHighlighter`.\n\n"
                            "```cpp\n"
                            "int main(int argc, char *argv[]) {\n"
                            "    QApplication app(argc, argv);\n"
                            "    CommonUi::applyTheme(&app);\n"
                            "    return app.exec();\n"
                            "}\n"
                            "```\n\n"
                            "## Features:\n"
                            "- **Semantic color palette**\n"
                            "- *Item delegates & hit testing*\n"
                            "- SingleInstance socket activation\n");
  } else if (language == QStringLiteral("C++")) {
    sample = QStringLiteral("#include <common-qt/theme.h>\n"
                            "#include <QApplication>\n\n"
                            "int main(int argc, char *argv[]) {\n"
                            "    QApplication app(argc, argv);\n"
                            "    CommonUi::applyTheme(&app);\n"
                            "    return app.exec();\n"
                            "}\n");
  } else if (language == QStringLiteral("Python")) {
    sample = QStringLiteral("#!/usr/bin/env python3\n"
                            "import sys, json\n\n"
                            "def main():\n"
                            "    payload = {\"status\": \"ok\", \"count\": 42}\n"
                            "    print(json.dumps(payload, indent=2))\n\n"
                            "if __name__ == '__main__':\n"
                            "    main()\n");
  } else if (language == QStringLiteral("JSON")) {
    sample = QStringLiteral("{\n"
                            "  \"application\": \"style-debugger\",\n"
                            "  \"version\": \"2.0.0\",\n"
                            "  \"palette\": {\n"
                            "    \"bg\": \"@window\",\n"
                            "    \"border\": \"@border\",\n"
                            "    \"accent\": \"@accent\"\n"
                            "  }\n"
                            "}\n");
  } else if (language == QStringLiteral("Bash")) {
    sample = QStringLiteral("#!/bin/bash\n"
                            "set -euo pipefail\n\n"
                            "echo \"Running automated test suite...\"\n"
                            "make -C build test\n"
                            "echo \"Done!\"\n");
  } else if (language == QStringLiteral("YAML")) {
    sample = QStringLiteral("name: tests\n"
                            "on:\n"
                            "  push:\n"
                            "    branches: [main]\n"
                            "jobs:\n"
                            "  build:\n"
                            "    runs-on: ubuntu-latest\n");
  } else if (language == QStringLiteral("SQL")) {
    sample = QStringLiteral("SELECT id, title, rating, status\n"
                            "FROM media_items\n"
                            "WHERE is_archived = 0 AND rating > 8.0\n"
                            "ORDER BY rating DESC;\n");
  } else if (language == QStringLiteral("CSS")) {
    sample = QStringLiteral("QPushButton {\n"
                            "  background-color: @selection;\n"
                            "  color: @text;\n"
                            "  border: 1px solid @border;\n"
                            "  border-radius: @radius-sm;\n"
                            "}\n"
                            "QPushButton:hover {\n"
                            "  background-color: @selection-hover;\n"
                            "}\n");
  } else if (language == QStringLiteral("Rust")) {
    sample = QStringLiteral("use std::error::Error;\n\n"
                            "fn main() -> Result<(), Box<dyn Error>> {\n"
                            "    println!(\"Ready\");\n"
                            "    Ok(())\n"
                            "}\n");
  }

  m_codeEditor->setPlainText(sample);

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  if (m_syntaxHighlighter) {
    m_syntaxHighlighter->setDefinitionName(language);
    m_syntaxHighlighter->rehighlight();
  }
#endif

  updateDocumentStatistics();
  emit statusMessage(QStringLiteral("Syntax language changed to: %1").arg(language));
}

void EditorSyntaxTab::updateDocumentStatistics() {
  const QString text = m_codeEditor->toPlainText();
  const int lines = text.count('\n') + (text.isEmpty() ? 0 : 1);
  const int chars = text.length();
  const int words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts).size();
  m_docStatsLabel->setText(QStringLiteral("Lines: %1  •  Words: %2  •  Characters: %3")
                               .arg(lines)
                               .arg(words)
                               .arg(chars));
}
