#include <common-qt/compact_line_edit.h>
#include <common-qt/inline_completer.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QApplication>
#include <QClipboard>
#include <QLineEdit>
#include <QMargins>
#include <QStyle>
#include <QStyleOptionFrame>
#include <QtTest>

namespace {

QRect changedBounds(const QImage &left, const QImage &right) {
  QRect bounds;
  for (int y = 0; y < left.height(); ++y) {
    for (int x = 0; x < left.width(); ++x) {
      const QColor before = left.pixelColor(x, y);
      const QColor after = right.pixelColor(x, y);
      if (qAbs(before.red() - after.red()) > 12 || qAbs(before.green() - after.green()) > 12 ||
          qAbs(before.blue() - after.blue()) > 12) {
        bounds = bounds.united(QRect(x, y, 1, 1));
      }
    }
  }
  return bounds;
}


} // namespace

class InlineCompleterTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void completesPrefixAndPaintsSuffixOnRegularAndCompactLineEdits();
  void completionHasAnUndoStepBetweenPasteAndTyping();
  void supportsCustomProviderLogicAndRightArrow();
  void matchPrefixListPrefersShortestThenAlphabetical();
  void doesNotSuggestForReadOnlyOrMaskedFields();
  void paintsTheSuffixAtTheOriginalGapAndBaseline();
  void paintsAfterTheCaretInACentredField();
  void destructionClearsTheActiveSuggestionProperty();
};

void InlineCompleterTest::initTestCase() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::installProxyStyle(qApp);
}

void InlineCompleterTest::completesPrefixAndPaintsSuffixOnRegularAndCompactLineEdits() {
  QLineEdit regular;
  CommonUi::CompactLineEdit compact;

  for (QLineEdit *edit : {&regular, static_cast<QLineEdit *>(&compact)}) {
    CommonUi::InlineCompleter completer(edit);
    completer.setPrefixCandidates({QStringLiteral("The Beatles"), QStringLiteral("The Beach Boys")});
    completer.attachTo(edit);
    edit->resize(260, edit->sizeHint().height());
    edit->show();
    QVERIFY(QTest::qWaitForWindowExposed(edit));

    edit->setText(QStringLiteral("tHe Bea"));
    QCOMPARE(completer.completionSuffix(), QStringLiteral("tles"));
    QVERIFY(CommonUi::InlineCompleter::hasActiveSuggestion(edit));
    edit->setFocus();
    QApplication::processEvents();

    QTest::keyClick(edit, Qt::Key_Tab);
    QCOMPARE(edit->text(), QStringLiteral("The Beatles"));
    QVERIFY(!completer.hasSuggestion());
    QVERIFY(!CommonUi::InlineCompleter::hasActiveSuggestion(edit));

    QTest::keyClick(edit, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(edit->text(), QStringLiteral("tHe Bea"));
    QTest::keyClick(edit, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(edit->text(), QStringLiteral("The Beatles"));

    edit->setText(QStringLiteral("tHe Bea"));
    QCOMPARE(completer.completionSuffix(), QStringLiteral("tles"));
    edit->setCursorPosition(2);
    QVERIFY(!completer.hasSuggestion());
  }
}

void InlineCompleterTest::completionHasAnUndoStepBetweenPasteAndTyping() {
  QLineEdit edit;
  CommonUi::InlineCompleter completer(&edit);
  completer.setPrefixCandidates({QStringLiteral("The Beatles")});
  completer.attachTo(&edit);

  QTest::keyClicks(&edit, "The ");
  // CTest runs offscreen, where the clipboard belongs to this process.
  QApplication::clipboard()->setText(QStringLiteral("Bea"));
  QTest::keyClick(&edit, Qt::Key_V, Qt::ControlModifier);
  QCOMPARE(edit.text(), QStringLiteral("The Bea"));
  QTest::keyClick(&edit, Qt::Key_Tab);
  QCOMPARE(edit.text(), QStringLiteral("The Beatles"));
  QTest::keyClicks(&edit, " Live");

  QTest::keyClick(&edit, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(edit.text(), QStringLiteral("The Beatles"));
  QTest::keyClick(&edit, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(edit.text(), QStringLiteral("The Bea"));
  QVERIFY(!edit.hasSelectedText());
  QCOMPARE(completer.completionSuffix(), QStringLiteral("tles"));
  QTest::keyClick(&edit, Qt::Key_Z, Qt::ControlModifier);
  QCOMPARE(edit.text(), QStringLiteral("The "));

  const auto redo = Qt::ControlModifier | Qt::ShiftModifier;
  QTest::keyClick(&edit, Qt::Key_Z, redo);
  QCOMPARE(edit.text(), QStringLiteral("The Bea"));
  QTest::keyClick(&edit, Qt::Key_Z, redo);
  QCOMPARE(edit.text(), QStringLiteral("The Beatles"));
  QTest::keyClick(&edit, Qt::Key_Z, redo);
  QCOMPARE(edit.text(), QStringLiteral("The Beatles Live"));
}

void InlineCompleterTest::matchPrefixListPrefersShortestThenAlphabetical() {
  const auto match = CommonUi::InlineCompleter::matchPrefixList(
      QStringLiteral("pa"), {QStringLiteral("path:"), QStringLiteral("password:")});
  QCOMPARE(match.fullText, QStringLiteral("path:"));
  QCOMPARE(match.suffix, QStringLiteral("th:"));

  // Same length: the alphabetical winner is stable across runs.
  const auto tie = CommonUi::InlineCompleter::matchPrefixList(
      QStringLiteral("ar"), {QStringLiteral("artist:"), QStringLiteral("author:")});
  QCOMPARE(tie.fullText, QStringLiteral("artist:"));

  // A fully typed candidate is not suggested again, an empty prefix matches
  // nothing, and the sensitivity is the caller's choice.
  QVERIFY(!CommonUi::InlineCompleter::matchPrefixList(QStringLiteral("path:"),
                                                      {QStringLiteral("path:")})
               .isValid());
  QVERIFY(!CommonUi::InlineCompleter::matchPrefixList(QString(), {QStringLiteral("path:")})
               .isValid());
  QVERIFY(!CommonUi::InlineCompleter::matchPrefixList(QStringLiteral("PA"),
                                                      {QStringLiteral("path:")},
                                                      Qt::CaseSensitive)
               .isValid());
}

void InlineCompleterTest::doesNotSuggestForReadOnlyOrMaskedFields() {
  QLineEdit edit;
  CommonUi::InlineCompleter completer(&edit);
  completer.setPrefixCandidates({QStringLiteral("The Beatles")});
  completer.attachTo(&edit);
  edit.setText(QStringLiteral("The Bea"));
  QCOMPARE(completer.completionSuffix(), QStringLiteral("tles"));

  QLineEdit readOnly;
  readOnly.setReadOnly(true);
  CommonUi::InlineCompleter readOnlyCompleter(&readOnly);
  readOnlyCompleter.setPrefixCandidates({QStringLiteral("The Beatles")});
  readOnlyCompleter.attachTo(&readOnly);
  readOnly.setText(QStringLiteral("The Bea"));
  QVERIFY(!readOnlyCompleter.hasSuggestion());

  QLineEdit masked;
  masked.setEchoMode(QLineEdit::Password);
  CommonUi::InlineCompleter maskedCompleter(&masked);
  maskedCompleter.setPrefixCandidates({QStringLiteral("The Beatles")});
  maskedCompleter.attachTo(&masked);
  masked.setText(QStringLiteral("The Bea"));
  QVERIFY(!maskedCompleter.hasSuggestion());
}

void InlineCompleterTest::paintsTheSuffixAtTheOriginalGapAndBaseline() {
  QLineEdit regular;
  CommonUi::CompactLineEdit compact;
  for (QLineEdit *edit : {&regular, static_cast<QLineEdit *>(&compact)}) {
    CommonUi::InlineCompleter completer(edit);
    completer.setPrefixCandidates({QStringLiteral("MMMM")});
    completer.attachTo(edit);
    edit->resize(280, edit->sizeHint().height());
    edit->show();
    QVERIFY(QTest::qWaitForWindowExposed(edit));
    edit->setFocus();

    // Matching glyphs make their painted bounds a meaningful baseline check:
    // different letters have different visible heights even on one text baseline.
    const QString typed = QStringLiteral("MMM");
    edit->setText(typed);
    QApplication::processEvents();
    const QImage withGhost = edit->grab().toImage();

    completer.setProvider({});
    QApplication::processEvents();
    const QImage typedOnly = edit->grab().toImage();

    edit->clear();
    QApplication::processEvents();
    const QImage empty = edit->grab().toImage();

    const QRect ghost = changedBounds(withGhost, typedOnly);
    const QRect ink = changedBounds(typedOnly, empty);
    QVERIFY(ghost.isValid());
    QVERIFY(ink.isValid());

    QStyleOptionFrame option;
    option.initFrom(edit);
    option.rect = edit->contentsRect();
    option.lineWidth = edit->hasFrame()
        ? edit->style()->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, edit)
        : 0;
    option.midLineWidth = 0;
    option.state |= QStyle::State_Sunken;
    option.features = QStyleOptionFrame::None;
    QRect textRect = edit->style()->subElementRect(QStyle::SE_LineEditContents, &option, edit);
    const QMargins margins = edit->textMargins();
    textRect.adjust(margins.left(), margins.top(), -margins.right(), -margins.bottom());

    // The typed text and the ghost suffix share one baseline, and the suffix
    // starts two pixels after the text, as the original artist completer did.
    const int expectedLeft =
        textRect.left() + edit->fontMetrics().horizontalAdvance(typed) + 2;
    QVERIFY2(qAbs(ghost.left() - expectedLeft) <= 1,
             qPrintable(QStringLiteral("ghost starts at %1, expected %2")
                            .arg(ghost.left())
                            .arg(expectedLeft)));
    // The regular line edit intentionally offsets the ghost paint by one
    // logical pixel. Font rasterization can move the changed-pixel center by
    // one additional row, even when both regions contain the same glyph.
    QVERIFY2(qAbs(ghost.center().y() - ink.center().y()) <= 2,
             qPrintable(QStringLiteral("ghost centre %1, text centre %2")
                            .arg(ghost.center().y())
                            .arg(ink.center().y())));
  }
}

void InlineCompleterTest::paintsAfterTheCaretInACentredField() {
  QLineEdit edit;
  edit.setAlignment(Qt::AlignCenter);
  edit.resize(260, edit.sizeHint().height());
  CommonUi::InlineCompleter completer(&edit);
  completer.setPrefixCandidates({QStringLiteral("The Beatles")});
  completer.attachTo(&edit);
  edit.show();
  QVERIFY(QTest::qWaitForWindowExposed(&edit));
  edit.setFocus();
  edit.setText(QStringLiteral("The Bea"));
  QApplication::processEvents();

  // Centred text does not start at the left edge of the field, so the ghost
  // suffix has to be placed from the caret rectangle rather than measured from
  // that edge; measuring from it painted the suffix over the typed text.
  const int caretLeft = edit.inputMethodQuery(Qt::ImCursorRectangle).toRect().left();
  const QImage withGhost = edit.grab().toImage();
  completer.setProvider({});
  QApplication::processEvents();
  const QImage withoutGhost = edit.grab().toImage();

  QRect painted;
  for (int y = 0; y < withGhost.height(); ++y) {
    for (int x = 0; x < withGhost.width(); ++x) {
      const QColor before = withoutGhost.pixelColor(x, y);
      const QColor after = withGhost.pixelColor(x, y);
      if (qAbs(before.red() - after.red()) > 12 || qAbs(before.green() - after.green()) > 12 ||
          qAbs(before.blue() - after.blue()) > 12) {
        painted = painted.united(QRect(x, y, 1, 1));
      }
    }
  }
  QVERIFY(painted.isValid());
  QVERIFY2(painted.left() >= caretLeft + 2,
           qPrintable(QStringLiteral("ghost text starts at %1, caret starts at %2")
                          .arg(painted.left())
                          .arg(caretLeft)));
}

void InlineCompleterTest::destructionClearsTheActiveSuggestionProperty() {
  QLineEdit edit;
  edit.setText(QStringLiteral("foo"));
  {
    CommonUi::InlineCompleter completer(&edit);
    completer.setPrefixCandidates({QStringLiteral("foobar")});
    completer.attachTo(&edit);
    QVERIFY(CommonUi::InlineCompleter::hasActiveSuggestion(&edit));
  }
  QVERIFY(!CommonUi::InlineCompleter::hasActiveSuggestion(&edit));
}

void InlineCompleterTest::supportsCustomProviderLogicAndRightArrow() {
  QLineEdit edit;
  CommonUi::InlineCompleter completer(&edit);
  completer.setProvider([](const QString &text, int) -> CommonUi::InlineCompleter::Suggestion {
    if (text == QLatin1String("foo")) {
      return {QStringLiteral("foobar"), QStringLiteral("bar")};
    }
    return {};
  });
  completer.attachTo(&edit);
  edit.show();
  QVERIFY(QTest::qWaitForWindowExposed(&edit));
  edit.setFocus();

  edit.setText(QStringLiteral("foo"));
  QCOMPARE(completer.completionSuffix(), QStringLiteral("bar"));
  QTest::keyClick(&edit, Qt::Key_Right);
  QCOMPARE(edit.text(), QStringLiteral("foobar"));
  QVERIFY(!completer.hasSuggestion());
}

QTEST_MAIN(InlineCompleterTest)
#include "inline_completer_test.moc"
