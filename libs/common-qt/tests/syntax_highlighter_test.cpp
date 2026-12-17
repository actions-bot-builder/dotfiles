#include <common-qt/syntax_highlighter.h>

#include <KSyntaxHighlighting/Theme>

#include <QTextCharFormat>
#include <QTextDocument>
#include <QtTest>

namespace {

/// Applies two ranges from inside a highlight pass and keeps what the
/// highlighter resolved for them. QSyntaxHighlighter only writes into the
/// document once a view lays the block out, but format() reports the pass's own
/// result, which is what applyFormat() decides.
class SingleTokenHighlighter : public CommonUi::SyntaxHighlighter {
public:
  SingleTokenHighlighter(QTextDocument *document, const KSyntaxHighlighting::Format &token)
      : CommonUi::SyntaxHighlighter(document), m_token(token) {}

  int tokenisedWeight() const { return m_tokenisedWeight; }
  QColor tokenisedColour() const { return m_tokenisedColour; }

protected:
  void highlightBlock(const QString &text) override {
    Q_UNUSED(text);
    applyFormat(0, 4, m_token);
    m_tokenisedWeight = format(2).fontWeight();
    m_tokenisedColour = format(2).foreground().color();
  }

private:
  KSyntaxHighlighting::Format m_token;
  int m_tokenisedWeight = 0;
  QColor m_tokenisedColour;
};

/// The first style a definition renders distinctly from plain text; invalid
/// when the repository has no definitions installed.
KSyntaxHighlighting::Format
firstHighlightedFormat(const KSyntaxHighlighting::Definition &definition) {
  for (const auto &format : definition.formats()) {
    if (format.textStyle() != KSyntaxHighlighting::Theme::Normal) {
      return format;
    }
  }
  return {};
}

} // namespace

class SyntaxHighlighterTest : public QObject {
  Q_OBJECT

private slots:
  void definitionForText();
  void definitionForFileName();
  void highlightedTokensGetMoreWeight();
};

void SyntaxHighlighterTest::definitionForText() {
  const struct {
    QString pinned;
    QString text;
    QString expected;
  } cases[] = {
      {QStringLiteral("Markdown"), QStringLiteral("# Note\n\nSome *markdown*."),
       QStringLiteral("Markdown")},
      // Pinning survives later text changes.
      {QStringLiteral("Markdown"), QStringLiteral("int main() { return 0; }"),
       QStringLiteral("Markdown")},
      {QString(), QStringLiteral("#!/usr/bin/env python3\nimport os\n\ndef f():\n"),
       QStringLiteral("Python")},
      {QString(), QStringLiteral("{\"name\": \"value\"}"), QStringLiteral("JSON")},
      {QString(), QStringLiteral("#include <string>\nint main() {}"), QStringLiteral("C++")},
      {QString(), QStringLiteral("plain words with no language"), QString()},
      {QString(),
       QString(CommonUi::SyntaxHighlighter::kMaxHighlightedCharacters + 1, QLatin1Char('a')),
       QString()},
  };

  for (const auto &entry : cases) {
    QTextDocument document;
    CommonUi::SyntaxHighlighter highlighter(&document, entry.pinned);
    highlighter.setText(entry.text);

    QCOMPARE(highlighter.definition().isValid(), !entry.expected.isEmpty());
    if (!entry.expected.isEmpty()) {
      QCOMPARE(highlighter.definition().name(), entry.expected);
    }
  }
}

void SyntaxHighlighterTest::definitionForFileName() {
  // An editor of a real file picks the language from the file's name, so a
  // buffer that does not look like its language is still highlighted, and a
  // name the repository does not know falls back to content detection.
  QTextDocument document;
  CommonUi::SyntaxHighlighter highlighter(&document);

  QVERIFY(highlighter.setDefinitionForFile(QStringLiteral("/tmp/notes.md"),
                                           QStringLiteral("plain words")));
  QCOMPARE(highlighter.definition().name(), QStringLiteral("Markdown"));

  QVERIFY(highlighter.setDefinitionForFile(QStringLiteral("/tmp/main.cpp"),
                                           QStringLiteral("plain words")));
  QCOMPARE(highlighter.definition().name(), QStringLiteral("C++"));

  QVERIFY(!highlighter.setDefinitionForFile(QStringLiteral("/tmp/unknown.zzz"),
                                            QStringLiteral("#!/usr/bin/env python3\n")));
  QCOMPARE(highlighter.definition().name(), QStringLiteral("Python"));
}

void SyntaxHighlighterTest::highlightedTokensGetMoreWeight() {
  KSyntaxHighlighting::Repository repository;
  const auto definition = repository.definitionForName(QStringLiteral("C++"));
  QVERIFY(definition.isValid());
  const auto token = firstHighlightedFormat(definition);
  QVERIFY(token.isValid());

  QTextDocument document;
  document.setPlainText(QStringLiteral("0123456789"));
  SingleTokenHighlighter highlighter(&document, token);
  highlighter.rehighlight();

  QVERIFY2(
      highlighter.tokenisedWeight() >= QFont::Bold,
      qPrintable(QStringLiteral("tokenised weight was %1").arg(highlighter.tokenisedWeight())));
  // The custom palette is applied in one format pass; it must not be replaced
  // by the weight overlay (which used to leave the token colour unset).
  QVERIFY(highlighter.tokenisedColour().isValid());
}

QTEST_MAIN(SyntaxHighlighterTest)
#include "syntax_highlighter_test.moc"
