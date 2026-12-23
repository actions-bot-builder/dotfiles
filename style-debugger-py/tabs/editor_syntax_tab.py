from __future__ import annotations

from PySide6.QtCore import (
    Qt,
)
from PySide6.QtGui import (
    QFont,
    QFontDatabase,
)
from PySide6.QtWidgets import (
    QCheckBox,
    QComboBox,
    QHBoxLayout,
    QLabel,
    QPlainTextEdit,
    QSlider,
    QVBoxLayout,
    QWidget,
)
import commonui


def build_tab(window) -> QWidget:
    from commonui_widgets import CodeTextEdit, SmallButton, SyntaxHighlighterAdapter

    page = QWidget()
    layout = QVBoxLayout(page)
    layout.setContentsMargins(8, 8, 8, 8)
    layout.setSpacing(8)

    controls = QWidget(page)
    controls_layout = QHBoxLayout(controls)
    controls_layout.setContentsMargins(0, 0, 0, 0)
    controls_layout.addWidget(QLabel("Language Definition:", controls))
    language = QComboBox(controls)
    language.setObjectName("syntaxLanguage")
    language.addItems(
        ["Markdown", "C++", "Python", "JSON", "Bash", "YAML", "SQL", "CSS", "Rust"]
    )
    controls_layout.addWidget(language)
    controls_layout.addSpacing(16)
    undo = SmallButton("Undo", controls)
    redo = SmallButton("Redo", controls)
    controls_layout.addWidget(undo)
    controls_layout.addWidget(redo)
    controls_layout.addSpacing(16)
    wrap = QCheckBox("Line Wrap", controls)
    controls_layout.addWidget(wrap)
    controls_layout.addSpacing(16)
    controls_layout.addWidget(QLabel("Font Size:", controls))
    font_size = QSlider(Qt.Orientation.Horizontal, controls)
    font_size.setObjectName("syntaxFontSize")
    font_size.setRange(10, 24)
    font_size.setValue(13)
    font_size.setFixedWidth(100)
    controls_layout.addWidget(font_size)
    controls_layout.addStretch(1)
    layout.addWidget(controls)

    editor = CodeTextEdit(page)
    editor.setObjectName("syntaxCodeEditor")
    editor.setLineNumbersVisible(True)
    editor.setLineWrapMode(QPlainTextEdit.LineWrapMode.NoWrap)
    font = QFontDatabase.systemFont(QFontDatabase.SystemFont.FixedFont)
    font.setPointSize(13)
    editor.setFont(font)
    layout.addWidget(editor, 1)

    stats = QLabel(page)
    stats.setObjectName("syntaxDocumentStats")
    commonui.variant(stats, "muted")
    layout.addWidget(stats)
    highlighter = SyntaxHighlighterAdapter(editor.document(), "Markdown", page)

    samples = {
        "Markdown": "# Style Debugger Markdown Showcase\n\n"
        "Highlighted dynamically via `CommonUi::SyntaxHighlighter`.\n\n"
        "```cpp\n"
        "int main(int argc, char *argv[]) {\n"
        "    QApplication app(argc, argv);\n"
        "    CommonUi::applyTheme(&app);\n"
        "    return app.exec();\n"
        "}\n"
        "```\n\n"
        "## Features:\n"
        "- **Shared theme tokens**\n"
        "- *Item delegates & hit testing*\n"
        "- SingleInstance socket activation\n",
        "C++": "#include <common-qt/theme.h>\n"
        "#include <QApplication>\n\n"
        "int main(int argc, char *argv[]) {\n"
        "    QApplication app(argc, argv);\n"
        "    CommonUi::applyTheme(&app);\n"
        "    return app.exec();\n"
        "}\n",
        "Python": "#!/usr/bin/env python3\n"
        "import sys, json\n\n"
        "def main():\n"
        "    payload = {\"status\": \"ok\", \"count\": 42}\n"
        "    print(json.dumps(payload, indent=2))\n\n"
        "if __name__ == '__main__':\n"
        "    main()\n",
        "JSON": "{\n"
        '  "application": "style-debugger",\n'
        '  "version": "2.0.0",\n'
        '  "palette": {\n'
        '    "bg": "@window",\n'
        '    "border": "@border",\n'
        '    "accent": "@accent"\n'
        "  }\n"
        "}\n",
        "Bash": "#!/bin/bash\n"
        "set -euo pipefail\n\n"
        'echo "Running automated test suite..."\n'
        "make -C build test\n"
        'echo "Done!"\n',
        "YAML": "name: tests\n"
        "on:\n"
        "  push:\n"
        "    branches: [main]\n"
        "jobs:\n"
        "  build:\n"
        "    runs-on: ubuntu-latest\n",
        "SQL": "SELECT id, title, rating, status\n"
        "FROM media_items\n"
        "WHERE is_archived = 0 AND rating > 8.0\n"
        "ORDER BY rating DESC;\n",
        "CSS": "QPushButton {\n"
        "  background-color: @selection;\n"
        "  color: @text;\n"
        "  border: 1px solid @border;\n"
        "  border-radius: @radius-sm;\n"
        "}\n"
        "QPushButton:hover {\n"
        "  background-color: @selection-hover;\n"
        "}\n",
        "Rust": "use std::error::Error;\n\n"
        "fn main() -> Result<(), Box<dyn Error>> {\n"
        '    println!("Ready");\n'
        "    Ok(())\n"
        "}\n",
    }

    def update_statistics() -> None:
        text = editor.toPlainText()
        lines = text.count("\n") + (0 if not text else 1)
        words = len([word for word in text.split(" ") if word])
        stats.setText(
            f"Lines: {lines}  •  Words: {words}  •  Characters: {len(text)}"
        )

    def update_language(name: str) -> None:
        editor.setPlainText(samples[name])
        highlighter.setDefinitionName(name)
        highlighter.rehighlight()
        update_statistics()
        window._note(f"Syntax language changed to: {name}")

    language.currentTextChanged.connect(update_language)
    editor.textChanged.connect(update_statistics)
    undo.clicked.connect(editor.undo)
    redo.clicked.connect(editor.redo)
    wrap.toggled.connect(
        lambda enabled: editor.setLineWrapMode(
            QPlainTextEdit.LineWrapMode.WidgetWidth
            if enabled
            else QPlainTextEdit.LineWrapMode.NoWrap
        )
    )
    font_size.valueChanged.connect(
        lambda size: editor.setFont(font_with_point_size(editor.font(), size))
    )
    update_language(language.currentText())
    return page


def font_with_point_size(font: QFont, size: int) -> QFont:
    resized = QFont(font)
    resized.setPointSize(size)
    return resized
