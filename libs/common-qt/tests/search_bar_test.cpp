#include <common-qt/history_completer.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_help_popover.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>

#include <QAbstractItemView>
#include <QAction>
#include <common-qt/widgets.h>
#include <QTextBrowser>
#include <QToolButton>
#include <QtTest>

class SearchBarTest : public QObject {
  Q_OBJECT

private slots:
  void highlightsOnlyConfiguredPrefixes();
  void highlightsAPrefixAtAnyTokenStart();
  void highlightsPrefixesVisibly();
  void typingUpdatesTheHighlightedPrefixes();
  void clearButtonShowsPointingHandCursor();
  void helpButtonShowsTheCustomPopover();
  void historyCompletionIsOptional();
  void historyCompletionPopupStaysClosedUntilToggled();
  void destroysAnEnabledHistoryCompleter();
  void historyPopupPaintsItsOutlineAndHoversWithoutSelecting();
  void completesGrammarPrefixesAfterTwoCharacters();
  void completesHistoryCaseSensitivelyWithFilterPrecedence();
};

namespace {

int greenishPixels(const QImage &image) {
  int count = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.green() >= pixel.red() + 40 && pixel.green() >= pixel.blue() + 20)
        ++count;
    }
  }
  return count;
}

QToolButton *findClearButton(QWidget &root) {
  for (QToolButton *button : root.findChildren<QToolButton *>()) {
    for (const QAction *action : button->actions()) {
      if (action->objectName() == QLatin1String("_q_qlineeditclearaction"))
        return button;
    }
  }
  return nullptr;
}

} // namespace

void SearchBarTest::highlightsOnlyConfiguredPrefixes() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes(
      {QStringLiteral("title:"), QStringLiteral("notes:"), QStringLiteral("related:")});
  bar.setText(QStringLiteral("title:suba notes:later related:nisemono plain word"));

  const auto spans = bar.highlightStringSpans();
  QCOMPARE(spans.size(), 3);
  QCOMPARE(bar.text().mid(spans[0].first, spans[0].second), QStringLiteral("title:"));
  QCOMPARE(bar.text().mid(spans[1].first, spans[1].second), QStringLiteral("notes:"));
  QCOMPARE(bar.text().mid(spans[2].first, spans[2].second), QStringLiteral("related:"));

  // A prefix that is only the tail of a longer word is not a filter.
  bar.setText(QStringLiteral("notcontent:TODO"));
  QVERIFY(bar.highlightStringSpans().isEmpty());

  // Removing the prefixes removes the pills.
  bar.setText(QStringLiteral("title:suba"));
  bar.setGrammarPrefixes({});
  QVERIFY(bar.highlightStringSpans().isEmpty());
}

void SearchBarTest::highlightsAPrefixAtAnyTokenStart() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes({QStringLiteral("content:")});
  // Multi-byte glyphs before the prefix must not shift the pill: offsets are
  // computed on the QString, so the span points at the prefix itself.
  bar.setText(QStringLiteral("ñandú content:TODO"));
  const int prefixStart = bar.text().indexOf(QStringLiteral("content:"));
  // The UTF-8 offset is larger than the QString one; the span uses the latter.
  QVERIFY(bar.text().toUtf8().indexOf("content:") > prefixStart);
  QCOMPARE(prefixStart, 6);

  const auto spans = bar.highlightStringSpans();
  QCOMPARE(spans.size(), 1);
  QCOMPARE(spans[0].first, prefixStart);
  QCOMPARE(spans[0].second, 8);
  QCOMPARE(bar.text().mid(spans[0].first, spans[0].second), QStringLiteral("content:"));

  // The grammar itself is case-sensitive, but the visual hint is not: the word
  // shape still reads as a filter.
  bar.setText(QStringLiteral("Content:TODO"));
  QCOMPARE(bar.highlightStringSpans().size(), 1);
}

void SearchBarTest::highlightsPrefixesVisibly() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes({QStringLiteral("content:")});
  bar.resize(360, 34);
  bar.show();
  QCoreApplication::processEvents();

  // The field background is painted by QLineEdit itself, so the highlight has
  // to survive it. A plain word has nothing green.
  bar.setText(QStringLiteral("TODO"));
  QCoreApplication::processEvents();
  const int withoutSpans = greenishPixels(bar.grab().toImage());
  QVERIFY2(withoutSpans < 20,
           qPrintable(QStringLiteral("unexpected green pixels: %1").arg(withoutSpans)));

  bar.setText(QStringLiteral("content:TODO"));
  QCoreApplication::processEvents();

  const int withSpans = greenishPixels(bar.grab().toImage());
  QVERIFY2(withSpans > 50,
           qPrintable(
               QStringLiteral("prefix highlight is not visible: %1 green pixels").arg(withSpans)));
}

void SearchBarTest::typingUpdatesTheHighlightedPrefixes() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes({QStringLiteral("title:")});
  bar.resize(360, 30);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QTest::keyClicks(&bar, QStringLiteral("title:example"));
  QCOMPARE(bar.text(), QStringLiteral("title:example"));
  const auto spans = bar.highlightStringSpans();
  QCOMPARE(spans.size(), 1);
  QCOMPARE(spans[0].first, 0);
  QCOMPARE(spans[0].second, 6);
}

void SearchBarTest::clearButtonShowsPointingHandCursor() {
  CommonUi::SearchBar bar;
  bar.resize(320, bar.sizeHint().height());
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  bar.setText(QStringLiteral("query"));
  QTRY_VERIFY(findClearButton(bar) != nullptr);
  QToolButton *clear = findClearButton(bar);
  QTRY_VERIFY(clear->isVisible());

  QTest::mouseMove(clear, clear->rect().center());
  QTRY_COMPARE(clear->cursor().shape(), Qt::PointingHandCursor);
  // QLineEdit's private clear icon button resets its cursor when its fade-in
  // animation advances; the installed filter must keep the pointing hand.
  QTest::qWait(250);
  QCOMPARE(clear->cursor().shape(), Qt::PointingHandCursor);

  QTest::mouseClick(clear, Qt::LeftButton);
  QCOMPARE(bar.text(), QString());
}

void SearchBarTest::helpButtonShowsTheCustomPopover() {
  CommonUi::SearchBar bar;
  bar.resize(360, 30);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));

  QVERIFY(bar.helpAction());
  QVERIFY(bar.actions().contains(bar.helpAction()));
  QVERIFY(!bar.helpAction()->icon().isNull());
  QVERIFY(!bar.helpVisible());

  bar.setHelpHtml(QStringLiteral("<h3>Search syntax</h3><p><code>title:suba</code></p>"));
  QVERIFY(bar.helpVisible());

  bar.helpAction()->trigger();
  QApplication::processEvents();

  auto *popover = bar.findChild<CommonUi::SearchHelpPopover *>();
  QVERIFY(popover);
  QVERIFY(popover->isVisible());
  QVERIFY(popover->browser()->toPlainText().contains(QStringLiteral("title:suba")));
  popover->close();

  // Empty documentation hides the question button again.
  bar.setHelpHtml(QString());
  QVERIFY(!bar.helpVisible());
}

void SearchBarTest::historyCompletionIsOptional() {
  CommonUi::SearchBar bar;
  QVERIFY(!bar.historyCompletionEnabled());
  QVERIFY(!bar.historyCompleter());
  // Apps that never enable suggestions can still call the shortcut handler.
  bar.showHistoryCompletions();
  bar.toggleHistoryCompletions();

  // Entries stored before completion is switched on are picked up by it.
  bar.setHistoryEntries({QStringLiteral("content:TODO"), QStringLiteral("ext:png")});
  bar.setHistoryCompletionEnabled(true);
  QVERIFY(bar.historyCompletionEnabled());

  auto *history = bar.historyCompleter();
  QVERIFY(history);
  QCOMPARE(history->entries(),
           (QStringList{QStringLiteral("content:TODO"), QStringLiteral("ext:png")}));

  bar.setHistoryCompletionEnabled(false);
  QVERIFY(!bar.historyCompletionEnabled());
  QVERIFY(!bar.historyCompleter());
}

void SearchBarTest::historyCompletionPopupStaysClosedUntilToggled() {
  CommonUi::SearchBar bar;
  bar.setHistoryEntries({QStringLiteral("gintama"), QStringLiteral("television")});
  bar.setHistoryCompletionEnabled(true);
  bar.show();
  bar.setFocus();
  QApplication::processEvents();

  QTest::keyClicks(&bar, QStringLiteral("gin"));
  QVERIFY(!bar.historyCompleter()->completionsVisible());

  bar.toggleHistoryCompletions();
  QVERIFY(bar.historyCompleter()->completionsVisible());
  bar.toggleHistoryCompletions();
  QVERIFY(!bar.historyCompleter()->completionsVisible());
}

// Destroying a bar with suggestions enabled frees its completer once.
void SearchBarTest::destroysAnEnabledHistoryCompleter() {
  {
    CommonUi::SearchBar bar;
    bar.setHistoryEntries({QStringLiteral("content:TODO")});
    bar.setHistoryCompletionEnabled(true);
    QVERIFY(bar.historyCompleter());
  }
}

void SearchBarTest::historyPopupPaintsItsOutlineAndHoversWithoutSelecting() {
  CommonUi::applyThemeConfig(CommonUi::defaultThemeConfig());
  CommonUi::installProxyStyle(qApp);
  CommonUi::SearchBar bar;
  bar.resize(300, bar.sizeHint().height());
  bar.setHistoryCompletionEnabled(true);
  bar.setHistoryEntries({QStringLiteral("First"), QStringLiteral("Second")});
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  bar.showHistoryCompletions();
  QAbstractItemView *view = bar.historyCompleter()->popup();
  QVERIFY(QTest::qWaitForWindowExposed(view));
  QWidget *viewport = view->viewport();

  const QRect row = view->visualRect(view->model()->index(1, 0));
  QVERIFY(!row.isEmpty());
  const QPoint target(row.right() - 12, row.center().y());
  const auto rowFill = [&] { return viewport->grab().toImage().pixelColor(target); };

  const QImage popup = view->grab().toImage();
  const int center = popup.width() / 2;
  const QColor outline = CommonUi::themeColor(CommonUi::ColorRole::Border);
  QCOMPARE(popup.pixelColor(center, 0), outline);
  QCOMPARE(popup.pixelColor(center, 1), outline);
  QVERIFY(popup.pixelColor(center, 2) != outline);
  QCOMPARE(popup.pixelColor(0, 0).alpha(), 0);

  const auto selected = view->selectionModel()->selectedIndexes();
  const QColor idle = rowFill();
  QTest::mouseMove(viewport, target);
  QTRY_VERIFY_WITH_TIMEOUT(rowFill() != idle, 1000);
  QCOMPARE(view->selectionModel()->selectedIndexes(), selected);

  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, target);
  QTRY_COMPARE(bar.text(), QStringLiteral("Second"));
  QVERIFY(!view->isVisible());
}

void SearchBarTest::completesGrammarPrefixesAfterTwoCharacters() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes({QStringLiteral("title:"), QStringLiteral("author:"),
                          QStringLiteral("artist:"), QStringLiteral("path:")});
  bar.resize(360, 34);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  bar.setFocus();

  bar.setText(QStringLiteral("p"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());

  bar.setText(QStringLiteral("pa"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("th:"));
  QTest::keyClick(&bar, Qt::Key_Tab);
  QCOMPARE(bar.text(), QStringLiteral("path:"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());

  bar.setText(QStringLiteral("path:mypath a"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());

  bar.setText(QStringLiteral("path:mypath au"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("thor:"));
  QTest::keyClick(&bar, Qt::Key_Tab);
  QCOMPARE(bar.text(), QStringLiteral("path:mypath author:"));

  // Quoted text must not trigger filter-prefix completion.
  bar.setText(QStringLiteral("author:\"pa"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());
}

void SearchBarTest::completesHistoryCaseSensitivelyWithFilterPrecedence() {
  CommonUi::SearchBar bar;
  bar.setGrammarPrefixes({QStringLiteral("path:"), QStringLiteral("content:")});
  bar.setHistoryEntries({QStringLiteral("pathologic"), QStringLiteral("cooking"),
                         QStringLiteral("Report Draft")});
  bar.resize(360, 34);
  bar.show();
  QVERIFY(QTest::qWaitForWindowExposed(&bar));
  bar.setFocus();

  // History completion stays off unless enabled.
  bar.setText(QStringLiteral("c"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());

  bar.setHistoryCompletionEnabled(true);
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("ooking"));

  // Case-sensitive history match.
  bar.setText(QStringLiteral("C"));
  QVERIFY(bar.inlineCompletionSuffix().isEmpty());
  bar.setText(QStringLiteral("R"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("eport Draft"));

  // Filters take precedence over history after 2 matching characters.
  bar.setText(QStringLiteral("p"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("athologic"));
  bar.setText(QStringLiteral("pa"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("th:"));
  QTest::keyClick(&bar, Qt::Key_Tab);
  QCOMPARE(bar.text(), QStringLiteral("path:"));

  bar.setText(QStringLiteral("co"));
  QCOMPARE(bar.inlineCompletionSuffix(), QStringLiteral("ntent:"));
}

QTEST_MAIN(SearchBarTest)
#include "search_bar_test.moc"
