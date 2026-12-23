#include "../NativeHighlighter.h"
#include "syntax_format_roles.h"

#include <QColor>
#include <QEventLoop>
#include <QFont>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickTextDocument>
#include <QScopedPointer>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextLayout>
#include <QTimer>
#include <QtTest>

namespace {

QObject *createObject(QQmlComponent &component, const QString &qml) {
    component.setData(qml.toUtf8(), QUrl(QStringLiteral("inmemory:/native-highlighter-test.qml")));
    if (component.isLoading()) {
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&component, &QQmlComponent::statusChanged, &loop,
                         [&loop](QQmlComponent::Status status) {
                             if (status != QQmlComponent::Loading) {
                                 loop.quit();
                             }
                         });
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        timer.start(10000);
        loop.exec();
    }
    if (!component.isReady()) {
        qWarning().noquote() << component.errorString();
        qWarning() << "QML component status:" << component.status();
        return nullptr;
    }
    QObject *object = component.create();
    if (!object) {
        for (const QQmlError &error : component.errors()) {
            qWarning().noquote() << error.toString();
        }
    }
    return object;
}

QQuickTextDocument *quickDocument(QObject *textEdit) {
    return textEdit ? textEdit->property("textDocument").value<QQuickTextDocument *>() : nullptr;
}

QTextCharFormat formatAt(QTextDocument *document, int position) {
    const QTextBlock block = document->findBlock(position);
    if (!block.isValid() || !block.layout()) {
        return {};
    }
    const int blockPosition = position - block.position();
    const auto ranges = block.layout()->formats();
    for (const QTextLayout::FormatRange &range : ranges) {
        if (blockPosition >= range.start && blockPosition < range.start + range.length) {
            return range.format;
        }
    }
    return {};
}

QString testPalette() {
    return QStringLiteral(R"qml(({
        successText: "#11aa22",
        errorText: "#aa1122",
        violet: "#8844cc",
        accent: "#2277dd",
        orange: "#dd8822",
        info: "#22aacc",
        warning: "#d8aa33",
        selection: "#115577",
        secondaryText: "#999999",
        primaryText: "#eeeeee"
    }))qml");
}

} // namespace

class NativeHighlighterTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        m_engine.addImportPath(QString::fromUtf8(COMMON_UI_QML_IMPORT_PATH));
        m_engine.addImportPath(QString::fromUtf8(WATCHERS_NATIVE_QML_IMPORT_PATH));
    }

    void codeEditorAppliesThemeColorAndTokenWeight() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\n"
                           "CodeEditor { width: 360; height: 160; syntaxLanguage: 'C++'; "
                           "text: 'int main() { return 0; }' }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);

        QObject *highlighter = editor->findChild<QObject *>(QStringLiteral("commonUiSyntaxHighlighter"));
        QVERIFY(highlighter);
        QTRY_COMPARE(highlighter->property("activeDefinition").toString(), QStringLiteral("C++"));
        QStringList definitions;
        QVERIFY(QMetaObject::invokeMethod(highlighter, "availableDefinitions", Qt::DirectConnection,
                                          Q_RETURN_ARG(QStringList, definitions)));
        QVERIFY(definitions.contains(QStringLiteral("C++")));

        QQuickTextDocument *quickDoc = highlighter->property("textDocument").value<QQuickTextDocument *>();
        QVERIFY(quickDoc);
        QTextDocument *document = quickDoc->textDocument();
        QVERIFY(document);

        const QVariantMap palette = highlighter->property("palette").toMap();
        const QColor expected = palette.value(QStringLiteral("warning")).value<QColor>();
        QVERIFY(expected.isValid());
        const QTextCharFormat format = formatAt(document, 0);
        QCOMPARE(format.foreground().color(), expected);
        QVERIFY(format.fontWeight() >= QFont::Bold);
    }

    void searchMatchesComposeWithSyntaxFormattingAndClearCleanly() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\n"
                           "CodeEditor { width: 360; height: 160; syntaxLanguage: 'C++'; "
                           "text: 'int main() { int value = 0; }' }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);

        QObject *highlighter = editor->findChild<QObject *>(QStringLiteral("commonUiSyntaxHighlighter"));
        QVERIFY(highlighter);
        QQuickTextDocument *quickDoc = highlighter->property("textDocument").value<QQuickTextDocument *>();
        QVERIFY(quickDoc);
        QTextDocument *document = quickDoc->textDocument();
        QVERIFY(document);

        QVERIFY(highlighter->setProperty("searchText", QStringLiteral("INT")));
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 2);
        const QVariantList matches = highlighter->property("searchMatches").toList();
        QCOMPARE(matches.at(0).toMap().value(QStringLiteral("start")).toInt(), 0);
        const int secondStart = matches.at(1).toMap().value(QStringLiteral("start")).toInt();
        QVERIFY(secondStart > 0);

        const QVariantMap palette = highlighter->property("palette").toMap();
        const QColor syntaxColor = palette.value(QStringLiteral("warning")).value<QColor>();
        QColor ordinaryBackground = palette.value(QStringLiteral("selection")).value<QColor>();
        ordinaryBackground.setAlpha(110);
        const QColor currentBackground = palette.value(QStringLiteral("accent")).value<QColor>();
        QVERIFY(syntaxColor.isValid());
        QVERIFY(currentBackground.isValid());

        const QTextCharFormat ordinary = formatAt(document, 0);
        QCOMPARE(ordinary.foreground().color(), syntaxColor);
        QVERIFY(ordinary.fontWeight() >= QFont::Bold);
        QCOMPARE(ordinary.background().color(), ordinaryBackground);

        QVERIFY(highlighter->setProperty("currentSearchMatch", 1));
        const QTextCharFormat current = formatAt(document, secondStart);
        QCOMPARE(current.foreground().color(), syntaxColor);
        QVERIFY(current.fontWeight() >= QFont::Bold);
        QCOMPARE(current.background().color(), currentBackground);
        QCOMPARE(current.underlineStyle(), QTextCharFormat::SingleUnderline);
        QCOMPARE(current.underlineColor(), palette.value(QStringLiteral("warning")).value<QColor>());

        QVERIFY(highlighter->setProperty("searchText", QString()));
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 0);
        QCOMPARE(highlighter->property("currentSearchMatch").toInt(), -1);
        const QTextCharFormat cleared = formatAt(document, 0);
        QCOMPARE(cleared.foreground().color(), syntaxColor);
        QVERIFY(cleared.background().color() != currentBackground);
        QCOMPARE(cleared.underlineStyle(), QTextCharFormat::NoUnderline);

        const int crossTokenStart = document->toPlainText().indexOf(QStringLiteral("int value"));
        QVERIFY(crossTokenStart >= 0);
        const QTextCharFormat keywordBeforeSearch = formatAt(document, crossTokenStart);
        const QTextCharFormat identifierBeforeSearch = formatAt(document, crossTokenStart + 4);
        QVERIFY(highlighter->setProperty("searchText", QStringLiteral("int value")));
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 1);
        QCOMPARE(highlighter->property("searchMatches").toList().first().toMap()
                     .value(QStringLiteral("start")).toInt(), crossTokenStart);
        const QTextCharFormat keywordDuringSearch = formatAt(document, crossTokenStart);
        const QTextCharFormat identifierDuringSearch = formatAt(document, crossTokenStart + 4);
        QCOMPARE(keywordDuringSearch.foreground().color(), keywordBeforeSearch.foreground().color());
        QCOMPARE(identifierDuringSearch.foreground().color(), identifierBeforeSearch.foreground().color());
        QCOMPARE(keywordDuringSearch.fontWeight(), keywordBeforeSearch.fontWeight());
        QCOMPARE(identifierDuringSearch.fontWeight(), identifierBeforeSearch.fontWeight());
        QCOMPARE(keywordDuringSearch.background().color(), ordinaryBackground);
        QCOMPARE(identifierDuringSearch.background().color(), ordinaryBackground);
    }

    void detectsLanguagesAndClearsUnknownOrOversizedDocuments() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\n"
                           "CodeEditor { width: 360; height: 160; text: '{\\\"status\\\": \\\"ok\\\"}' }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);

        QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(), QStringLiteral("JSON"));
        editor->setProperty("text", QStringLiteral("#!/usr/bin/env python3\nimport sys\n"));
        QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(), QStringLiteral("Python"));

        QObject *highlighter = editor->findChild<QObject *>(QStringLiteral("commonUiSyntaxHighlighter"));
        QVERIFY(highlighter);
        QQuickTextDocument *quickDoc = highlighter->property("textDocument").value<QQuickTextDocument *>();
        QVERIFY(quickDoc);
        const QColor previousHighlight = formatAt(quickDoc->textDocument(), 0).foreground().color();
        QVERIFY(previousHighlight.isValid());
        editor->setProperty("syntaxLanguage", QStringLiteral("missing definition"));
        QTRY_VERIFY(editor->property("activeSyntaxLanguage").toString().isEmpty());
        QTRY_VERIFY(formatAt(quickDoc->textDocument(), 0).foreground().color() != previousHighlight);

        editor->setProperty("syntaxLanguage", QString());
        QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(), QStringLiteral("Python"));
        editor->setProperty("text", QString(NativeHighlighter::kMaxHighlightedCharacters + 1,
                                             QLatin1Char('x')));
        QTRY_VERIFY(editor->property("activeSyntaxLanguage").toString().isEmpty());
        QTRY_VERIFY(formatAt(quickDoc->textDocument(), 0).foreground().color() != previousHighlight);
    }

    void filePathSelectionMatchesCommonQtDetectionContract() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\n"
                           "CodeEditor { width: 360; height: 160; "
                           "text: '#!/usr/bin/env python3\\nprint(42)' }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);

        KSyntaxHighlighting::Repository repository;
        const struct {
            QString filePath;
            QString text;
        } cases[] = {
            {QStringLiteral("/tmp/main.cpp"), QStringLiteral("#!/usr/bin/env python3\nprint(42)")},
            {QStringLiteral("/tmp/notes.unknown"), QStringLiteral("#!/usr/bin/env python3\nprint(42)")},
            {QString(), QStringLiteral("name: sample\nversion: 1")},
            {QString(), QStringLiteral("set -euo pipefail\necho ready")},
            {QString(), QStringLiteral("plain words with no language")},
        };

        for (const auto &entry : cases) {
            editor->setProperty("filePath", entry.filePath);
            editor->setProperty("text", entry.text);
            const auto expected = entry.filePath == QStringLiteral("/tmp/main.cpp")
                                     ? repository.definitionForFileName(QStringLiteral("main.cpp"))
                                     : CommonUi::Internal::detectSyntaxDefinition(repository, entry.text);
            QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(),
                         expected.isValid() ? expected.name() : QString());
        }

        editor->setProperty("filePath", QStringLiteral("/tmp/main.cpp"));
        editor->setProperty("syntaxLanguage", QStringLiteral("Markdown"));
        QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(), QStringLiteral("Markdown"));
    }

    void automaticDetectionUsesTheSharedCommonQtHelper() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\n"
                           "CodeEditor { width: 360; height: 160; }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);

        KSyntaxHighlighting::Repository repository;
        const QStringList samples = {
            QStringLiteral("{\"status\": \"ok\"}"),
            QStringLiteral("#!/usr/bin/env python3\nimport sys\n"),
            QStringLiteral("#include <string>\nint main() { return 0; }"),
            QStringLiteral("name: sample\nversion: 1"),
            QStringLiteral("set -euo pipefail\necho ready"),
            QStringLiteral("plain words with no language"),
        };
        for (const QString &sample : samples) {
            const auto expected = CommonUi::Internal::detectSyntaxDefinition(repository, sample);
            editor->setProperty("text", sample);
            QTRY_COMPARE(editor->property("activeSyntaxLanguage").toString(),
                         expected.isValid() ? expected.name() : QString());
        }
    }

    void largeDocumentsSkipSynchronousSearchAndRecoverWhenSmaller() {
        QQmlComponent component(&m_engine);
        QObject *rawEditor = createObject(
            component,
            QStringLiteral("import CommonUi\nCodeEditor { width: 360; height: 160; "
                           "syntaxLanguage: 'C++'; text: 'needle' }"));
        QVERIFY2(rawEditor, qPrintable(component.errorString()));
        QScopedPointer<QObject> editor(rawEditor);
        QObject *highlighter = editor->findChild<QObject *>(QStringLiteral("commonUiSyntaxHighlighter"));
        QVERIFY(highlighter);
        QVERIFY(highlighter->setProperty("searchText", QStringLiteral("needle")));
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 1);

        editor->setProperty("text", QString(NativeHighlighter::kMaxSearchableCharacters + 1,
                                             QLatin1Char('x')));
        QTRY_VERIFY(highlighter->property("searchLimited").toBool());
        QVERIFY(highlighter->property("searchMatches").toList().isEmpty());

        editor->setProperty("text", QStringLiteral("needle"));
        QTRY_VERIFY(!highlighter->property("searchLimited").toBool());
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 1);
    }

    void rebindsDocumentsAndDetachesWhenQuickItemDies() {
        const QString qml = QStringLiteral(
                                "import QtQuick\n"
                                "import Watchers.Native 1.0\n"
                                "Item {\n"
                                "  TextEdit { id: first; objectName: 'first'; text: 'int firstValue = 1;' }\n"
                                "  TextEdit { id: second; objectName: 'second'; text: 'int secondValue = 2;' }\n"
                                "  NativeHighlighter { objectName: 'highlighter'; "
                                "textDocument: first ? first.textDocument : null; "
                                "definition: 'C++'; palette: ") +
                            testPalette() + QStringLiteral(" }\n}");
        QQmlComponent component(&m_engine);
        QObject *rawRoot = createObject(component, qml);
        QVERIFY2(rawRoot, qPrintable(component.errorString()));
        QScopedPointer<QObject> root(rawRoot);

        QObject *first = root->findChild<QObject *>(QStringLiteral("first"));
        QObject *second = root->findChild<QObject *>(QStringLiteral("second"));
        QObject *highlighter = root->findChild<QObject *>(QStringLiteral("highlighter"));
        QVERIFY(first);
        QVERIFY(second);
        QVERIFY(highlighter);

        QPointer<QQuickTextDocument> firstDocument = quickDocument(first);
        QPointer<QQuickTextDocument> secondDocument = quickDocument(second);
        QVERIFY(firstDocument);
        QVERIFY(secondDocument);
        QCOMPARE(highlighter->property("textDocument").value<QQuickTextDocument *>(), firstDocument.data());

        const QColor expected = highlighter->property("palette").toMap()
                                    .value(QStringLiteral("warning")).value<QColor>();
        QVERIFY(expected.isValid());
        QTRY_COMPARE(formatAt(firstDocument->textDocument(), 0).foreground().color(), expected);

        QVERIFY(highlighter->setProperty("textDocument", QVariant::fromValue(secondDocument.data())));
        QTRY_COMPARE(highlighter->property("textDocument").value<QQuickTextDocument *>(), secondDocument.data());
        QTRY_COMPARE(formatAt(secondDocument->textDocument(), 0).foreground().color(), expected);

        QVERIFY(highlighter->setProperty("searchText", QStringLiteral("secondValue")));
        QTRY_COMPARE(highlighter->property("searchMatches").toList().size(), 1);

        delete second;
        QTRY_VERIFY(secondDocument.isNull());
        QTRY_VERIFY(highlighter->property("textDocument").value<QQuickTextDocument *>() == nullptr);
        QTRY_VERIFY(highlighter->property("searchMatches").toList().isEmpty());
        QVERIFY(highlighter->setProperty("textDocument", QVariant::fromValue(firstDocument.data())));
        QTRY_COMPARE(highlighter->property("textDocument").value<QQuickTextDocument *>(), firstDocument.data());

        delete first;
        QTRY_VERIFY(firstDocument.isNull());
        QTRY_VERIFY(highlighter->property("textDocument").value<QQuickTextDocument *>() == nullptr);
        QVERIFY(highlighter->property("activeDefinition").toString().isEmpty());
    }

private:
    QQmlEngine m_engine;
};

QTEST_MAIN(NativeHighlighterTest)
#include "tst_native_highlighter.moc"
