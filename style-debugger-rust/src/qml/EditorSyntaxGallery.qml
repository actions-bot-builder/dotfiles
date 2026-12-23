import QtQuick
import QtQuick.Layouts
import CommonUi
import style_debugger_rust as App

// The Editor && Syntax tab: the language picker, editor actions, line-wrap and
// font-size controls, the code editor and its document statistics, ported from
// `tabs/editor_syntax_tab.cpp`.
//
// CodeEditor uses the CommonUi native adapter over TextEdit's QTextDocument,
// sharing the same KSyntaxHighlighting definitions and theme roles as C++.
Rectangle {
    id: page

    color: Theme.window

    readonly property var languages: ["Markdown", "C++", "Python", "JSON", "Bash",
                                      "YAML", "SQL", "CSS", "Rust"]

    readonly property var samples: ({
        "Markdown": "# Style Debugger Markdown Showcase\n\n"
                    + "Highlighted dynamically via `CommonUi::SyntaxHighlighter`.\n\n"
                    + "```cpp\n"
                    + "int main(int argc, char *argv[]) {\n"
                    + "    QApplication app(argc, argv);\n"
                    + "    CommonUi::applyTheme(&app);\n"
                    + "    return app.exec();\n"
                    + "}\n"
                    + "```\n\n"
                    + "## Features:\n"
                    + "- **Semantic color palette**\n"
                    + "- *Item delegates & hit testing*\n"
                    + "- SingleInstance socket activation\n",
        "C++": "#include <common-qt/theme.h>\n#include <QApplication>\n\n"
               + "int main(int argc, char *argv[]) {\n"
               + "    QApplication app(argc, argv);\n"
               + "    CommonUi::applyTheme(&app);\n"
               + "    return app.exec();\n"
               + "}\n",
        "Python": "#!/usr/bin/env python3\nimport sys, json\n\n"
                  + "def main():\n"
                  + "    payload = {\"status\": \"ok\", \"count\": 42}\n"
                  + "    print(json.dumps(payload, indent=2))\n\n"
                  + "if __name__ == '__main__':\n"
                  + "    main()\n",
        "JSON": "{\n  \"application\": \"style-debugger\",\n  \"version\": \"2.0.0\",\n"
                + "  \"palette\": {\n    \"bg\": \"@window\",\n    \"border\": \"@border\",\n"
                + "    \"accent\": \"@accent\"\n  }\n}\n",
        "Bash": "#!/bin/bash\nset -euo pipefail\n\n"
                + "echo \"Running automated test suite...\"\n"
                + "make -C build test\necho \"Done!\"\n",
        "YAML": "name: tests\non:\n  push:\n    branches: [main]\n"
                + "jobs:\n  build:\n    runs-on: ubuntu-latest\n",
        "SQL": "SELECT id, title, rating, status\nFROM media_items\n"
               + "WHERE is_archived = 0 AND rating > 8.0\nORDER BY rating DESC;\n",
        "CSS": "QPushButton {\n  background-color: @selection;\n  color: @text;\n"
               + "  border: 1px solid @border;\n  border-radius: @radius-sm;\n}\n"
               + "QPushButton:hover {\n  background-color: @selection-hover;\n}\n",
        "Rust": "use std::error::Error;\n\nfn main() -> Result<(), Box<dyn Error>> {\n"
                + "    println!(\"Ready\");\n    Ok(())\n}\n"
    })

    property string language: "Markdown"
    property int editorFontSize: Theme.fontSize
    property bool wrapLines: false

    readonly property string documentText: editor.text

    readonly property int documentLines: {
        const text = documentText
        if (text.length === 0)
            return 0
        return text.split("\n").length
    }

    readonly property int documentWords: documentText.split(" ").filter(function (word) {
        return word.length > 0
    }).length

    readonly property int documentCharacters: documentText.length

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        spacing: Theme.smallPadding

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space8

            Label {
                text: qsTr("Language Definition:")
                textStyle: "caption"
            }

            ComboBox {
                id: languageCombo

                Layout.preferredWidth: 88
                model: page.languages
                currentIndex: 0
                onActivated: page.language = page.languages[currentIndex]
            }

            Item { Layout.preferredWidth: Theme.space16 }

            Button {
                text: qsTr("Undo")
                compact: true
                onClicked: editor.undo()
            }

            Button {
                text: qsTr("Redo")
                compact: true
                onClicked: editor.redo()
            }

            Item { Layout.preferredWidth: Theme.space16 }

            CheckBox {
                text: qsTr("Line Wrap")
                checked: page.wrapLines
                onToggled: page.wrapLines = checked
            }

            Item { Layout.preferredWidth: Theme.space16 }

            Label {
                text: qsTr("Font Size:")
                textStyle: "caption"
            }

            Slider {
                Layout.preferredWidth: 100
                from: 10
                to: 24
                stepSize: 1
                value: page.editorFontSize
                onValueChanged: page.editorFontSize = Math.round(value)
            }

            Item { Layout.fillWidth: true }
        }

        CodeEditor {
            id: editor

            Layout.fillWidth: true
            Layout.fillHeight: true
            syntaxLanguage: page.language
            lineNumbersVisible: true
            wrapLines: page.wrapLines
            font.pixelSize: page.editorFontSize * 1.3333333
        }

        Label {
            text: qsTr("Lines: %1  •  Words: %2  •  Characters: %3")
                  .arg(page.documentLines)
                  .arg(page.documentWords)
                  .arg(page.documentCharacters)
            textStyle: "caption"
        }
    }

    onLanguageChanged: {
        editor.text = page.samples[page.language]
        editor.cursorPosition = 0
        App.Backend.announce(qsTr("Syntax language changed to: %1").arg(page.language))
    }

    Component.onCompleted: editor.text = page.samples[page.language]
}
