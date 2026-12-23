#include "cliplistmodel.h"
#include "mainwindow.h"

#include <common-qt/history_completer.h>
#include <common-qt/json_store.h>
#include <common-qt/search_bar.h>
#include <common-qt/shortcut_help_dialog.h>
#include <common-qt/shortcut_map.h>

#include <common-qt/widgets.h>
#include <QtTest>

namespace {

QDialog *visibleFullscreenTextDialog() {
  for (QWidget *widget : QApplication::topLevelWidgets()) {
    auto *dialog = qobject_cast<QDialog *>(widget);
    if (dialog && dialog->isVisible() &&
        dialog->findChild<QPlainTextEdit *>(QStringLiteral("fullscreenText"))) {
      return dialog;
    }
  }
  return nullptr;
}

} // namespace

class ShortcutsTest : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void shortcutHelpIsShownUnderSearchRow();
  void settingsButtonIsBesideSearch();
  void f1OpensShortcutCheatSheet();
  void ctrl1TogglesPinnedFilter();
  void ctrl2TogglesCaseSensitiveSearch();
  void ctrl3TogglesRegexSearch();
  void searchBarHighlightsFilterPrefixesAndShowsHelp();
  void ctrlPPinsAndUnpinsCurrentlyFocusedItem();
  void downFromSearchLoadsMoreHistoryPages();
  void spaceOpensUntrimmedTextFullscreen();
  void idleTimeoutFiresWhenUnfocused();
  void savesLastFortyQueriesAndAutocompletes();

private:
  QListView *listView() const { return m_browser->findChild<QListView *>(); }
  QLineEdit *searchEdit() const {
    return m_browser->findChild<QLineEdit *>("searchEdit");
  }
  QCheckBox *pinnedFilterButton() const {
    return m_browser->findChild<QCheckBox *>("pinnedFilterButton");
  }
  QCheckBox *caseSensitiveCheck() const {
    return m_browser->findChild<QCheckBox *>("caseSensitiveCheck");
  }
  QCheckBox *regexCheck() const {
    return m_browser->findChild<QCheckBox *>("regexCheck");
  }
  QPushButton *settingsButton() const {
    return m_browser->findChild<QPushButton *>("settingsButton");
  }
  QPushButton *pinButton() const {
    return m_browser->findChild<QPushButton *>("pinButton");
  }
  ClipListModel *listModel() const {
    return qobject_cast<ClipListModel *>(listView()->model());
  }

  std::unique_ptr<QTemporaryDir> m_pinDir;
  QByteArray m_previousPinDir;
  ClipHistBrowser *m_browser = nullptr;
};

void ShortcutsTest::init() {
  m_pinDir = std::make_unique<QTemporaryDir>();
  QVERIFY(m_pinDir->isValid());
  m_previousPinDir = qgetenv("CLIPHIST_GUI_PIN_DIR");
  qputenv("CLIPHIST_GUI_PIN_DIR", m_pinDir->path().toUtf8());

  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));

  QVERIFY(listView());
  QVERIFY(searchEdit());
  QVERIFY(pinnedFilterButton());
  QVERIFY(settingsButton());
  QVERIFY(pinButton());
  QVERIFY(listModel());

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 3, 10000);
}

void ShortcutsTest::cleanup() {
  delete m_browser;
  m_browser = nullptr;

  qunsetenv("CLIPHIST_MOCK_COUNT");
  qunsetenv("CLIPHIST_MOCK_DECODE_TEXT");
  qunsetenv("CLIPHIST_GUI_IDLE_TIMEOUT_MS");
  qunsetenv("CLIPHIST_GUI_KEEP_OPEN_ON_IDLE");

  if (m_previousPinDir.isNull()) {
    qunsetenv("CLIPHIST_GUI_PIN_DIR");
  } else {
    qputenv("CLIPHIST_GUI_PIN_DIR", m_previousPinDir);
  }
  m_pinDir.reset();
}

void ShortcutsTest::shortcutHelpIsShownUnderSearchRow() {
  auto *help = m_browser->findChild<QLabel *>(QStringLiteral("shortcutHelpLabel"));
  QVERIFY(help);
  QVERIFY(help->isVisible());
  QCOMPARE(help->text(),
           QStringLiteral("Press %1 to toggle fullscreen preview")
               .arg(CommonUi::ShortcutMap::keyLabel(QKeySequence(Qt::Key_Space))));

  const int searchBottom = searchEdit()->mapTo(m_browser, QPoint(0, searchEdit()->height())).y();
  const int filterTop = pinnedFilterButton()->mapTo(m_browser, QPoint(0, 0)).y();
  const int helpTop = help->mapTo(m_browser, QPoint(0, 0)).y();
  const int listTop = listView()->mapTo(m_browser, QPoint(0, 0)).y();
  QVERIFY(filterTop >= searchBottom);
  QVERIFY(qAbs(filterTop - helpTop) <= 4);
  QVERIFY(helpTop < listTop);
}

void ShortcutsTest::settingsButtonIsBesideSearch() {
  auto *button = settingsButton();
  QVERIFY(button->isVisible());
  const int searchRight = searchEdit()->mapTo(m_browser, QPoint(searchEdit()->width(), 0)).x();
  const int buttonLeft = button->mapTo(m_browser, QPoint(0, 0)).x();
  const int searchTop = searchEdit()->mapTo(m_browser, QPoint(0, 0)).y();
  const int buttonTop = button->mapTo(m_browser, QPoint(0, 0)).y();
  QVERIFY(buttonLeft >= searchRight);
  QVERIFY(qAbs(searchTop - buttonTop) <= 4);
}

void ShortcutsTest::f1OpensShortcutCheatSheet() {
  searchEdit()->setFocus();
  QTest::keyClick(searchEdit(), Qt::Key_F1);

  CommonUi::ShortcutHelpDialog *dialog = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT((dialog = m_browser->findChild<CommonUi::ShortcutHelpDialog *>()), 2000);
  QTRY_VERIFY(dialog->isVisible());
  QVERIFY(dialog->entryCount() >= 5);
}

void ShortcutsTest::ctrl1TogglesPinnedFilter() {
  auto *filter = pinnedFilterButton();
  auto *search = searchEdit();

  QVERIFY(!filter->isChecked());
  QCOMPARE(listView()->model()->rowCount(), 3);

  search->setFocus();
  QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(filter->isChecked());
  QCOMPARE(listView()->model()->rowCount(), 0);

  QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(!filter->isChecked());
  QCOMPARE(listView()->model()->rowCount(), 3);

  const std::optional<ClipEntry> second = listModel()->entryAt(1);
  QVERIFY(second);
  const QString secondId = second->entryId;
  m_browser->pinEntry(*second);

  QTest::keyClick(search, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(filter->isChecked());
  QCOMPARE(listView()->model()->rowCount(), 1);
  QCOMPARE(listView()->model()->index(0, 0).data(Qt::DisplayRole).toString(),
           QStringLiteral("Second clip entry"));
  QVERIFY(listView()->model()
              ->index(0, 0)
              .data(ClipListModel::IsPinnedRole)
              .toBool());
  QVERIFY(m_browser->isPinned(secondId));
}

void ShortcutsTest::ctrl2TogglesCaseSensitiveSearch() {
  auto *check = caseSensitiveCheck();
  auto *search = searchEdit();
  QVERIFY(check);
  QVERIFY(!check->isChecked());

  search->setText(QStringLiteral("first"));
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 1, 2000);

  search->setFocus();
  QTest::keyClick(search, Qt::Key_2, Qt::ControlModifier);
  QVERIFY(check->isChecked());
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 0, 2000);

  QTest::keyClick(search, Qt::Key_2, Qt::ControlModifier);
  QVERIFY(!check->isChecked());
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 1, 2000);
}

void ShortcutsTest::ctrl3TogglesRegexSearch() {
  auto *check = regexCheck();
  auto *search = searchEdit();
  QVERIFY(check);
  QVERIFY(!check->isChecked());

  search->setText(QStringLiteral("First.*entry"));
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 0, 2000);

  search->setFocus();
  QTest::keyClick(search, Qt::Key_3, Qt::ControlModifier);
  QVERIFY(check->isChecked());
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 1, 2000);

  QTest::keyClick(search, Qt::Key_3, Qt::ControlModifier);
  QVERIFY(!check->isChecked());
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 0, 2000);
}

void ShortcutsTest::searchBarHighlightsFilterPrefixesAndShowsHelp() {
  auto *bar = m_browser->findChild<CommonUi::SearchBar *>();
  QVERIFY(bar);
  QVERIFY(bar->helpVisible());
  QVERIFY(bar->helpAction());
  QVERIFY(bar->helpAction()->isVisible());
  QCOMPARE(bar->grammarPrefixes(),
           QStringList({QStringLiteral("not:"), QStringLiteral("type:")}));

  bar->setText(QStringLiteral("not:foo type:image"));
  QCOMPARE(bar->highlightStringSpans().size(), 2);
}

void ShortcutsTest::ctrlPPinsAndUnpinsCurrentlyFocusedItem() {
  auto *model = listModel();
  auto *list = listView();
  QCOMPARE(list->currentIndex().row(), 0);
  const QString firstId = model->entryAt(0)->entryId;
  const QString secondId = model->entryAt(1)->entryId;

  QTest::keyClick(searchEdit(), Qt::Key_P, Qt::ControlModifier);
  QVERIFY(m_browser->isPinned(firstId));
  QVERIFY(list->model()->index(0, 0).data(ClipListModel::IsPinnedRole).toBool());
  QVERIFY(pinButton()->isChecked());
  QCOMPARE(pinButton()->text(), QStringLiteral("Unpin"));

  QTest::keyClick(searchEdit(), Qt::Key_P, Qt::ControlModifier);
  QVERIFY(!m_browser->isPinned(firstId));
  QCOMPARE(pinButton()->text(), QStringLiteral("Pin"));

  list->setCurrentIndex(model->index(1, 0));
  QTest::keyClick(list, Qt::Key_P, Qt::ControlModifier);
  QVERIFY(m_browser->isPinned(secondId));
  QVERIFY(!m_browser->isPinned(firstId));

  QTest::keyClick(list, Qt::Key_P, Qt::ControlModifier);
  QVERIFY(!m_browser->isPinned(secondId));
}

void ShortcutsTest::downFromSearchLoadsMoreHistoryPages() {
  delete m_browser;
  qputenv("CLIPHIST_MOCK_COUNT", "250");
  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  QVERIFY(listView());
  QVERIFY(searchEdit());

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 100, 20000);

  auto *search = searchEdit();
  QVERIFY(search->text().isEmpty());
  for (const int loaded : {100, 200}) {
    QAbstractItemModel *model = listView()->model();
    QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), loaded, 20000);
    listView()->setCurrentIndex(model->index(loaded - 2, 0));
    search->setFocus();
    QTest::keyClick(search, Qt::Key_Down);
    QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() > loaded, 20000);
  }

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 250, 20000);
}

void ShortcutsTest::spaceOpensUntrimmedTextFullscreen() {
  QStringList lines;
  for (int i = 0; i < 120; ++i) {
    lines.append(QStringLiteral("line %1").arg(i));
  }
  const QString fullText = lines.join(QLatin1Char('\n'));
  qputenv("CLIPHIST_MOCK_DECODE_TEXT", fullText.toUtf8());

  // Row 1 has not been decoded yet, so it exercises the asynchronous decode
  // path that the fullscreen shortcut has to wait for.
  auto *list = listView();
  list->setCurrentIndex(list->model()->index(1, 0));
  list->setFocus();

  QTest::keyClick(list, Qt::Key_Space);

  QPointer<QDialog> dialog;
  QTRY_VERIFY_WITH_TIMEOUT((dialog = visibleFullscreenTextDialog()), 10000);
  auto *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("fullscreenText"));
  QVERIFY(text);
  QCOMPARE(text->toPlainText(), fullText);

  QTest::keyClick(text, Qt::Key_Space);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
}

void ShortcutsTest::idleTimeoutFiresWhenUnfocused() {
  delete m_browser;
  m_browser = nullptr;
  qputenv("CLIPHIST_GUI_IDLE_TIMEOUT_MS", "50");
  qputenv("CLIPHIST_GUI_KEEP_OPEN_ON_IDLE", "1");

  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));

  QSignalSpy spy(m_browser, &ClipHistBrowser::idleTimeout);
  m_browser->hide();
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
}

void ShortcutsTest::savesLastFortyQueriesAndAutocompletes() {
  const QString historyPath = CommonUi::JsonStore::cachePath(
      QStringLiteral("cliphist-gui"), QStringLiteral("query_history.json"));
  QFile::remove(historyPath);

  QJsonArray seed;
  for (int i = 45; i >= 1; --i) {
    seed.append(QStringLiteral("entry_%1").arg(i));
  }
  QVERIFY(CommonUi::JsonStore::writeArray(historyPath, seed));

  delete m_browser;
  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));

  auto *bar = m_browser->findChild<CommonUi::SearchBar *>();
  QVERIFY(bar);
  QVERIFY(bar->historyCompletionEnabled());
  QCOMPARE(bar->historyCompleter()->entries().size(), 40);

  // Copy triggers immediate persistence and trims to 40 newest queries.
  bar->setText(QStringLiteral("First"));
  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 1, 2000);
  auto *copyBtn = m_browser->findChild<QPushButton *>(QStringLiteral("copyButton"));
  QVERIFY(copyBtn);
  QTRY_VERIFY(copyBtn->isEnabled());
  copyBtn->click();
  const QJsonArray stored = CommonUi::JsonStore::readArray(historyPath);
  QCOMPARE(stored.size(), 40);
  QCOMPARE(stored.first().toString(), QStringLiteral("First"));

  // Reopen and verify case-sensitive history completion and filter precedence.
  delete m_browser;
  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));
  bar = m_browser->findChild<CommonUi::SearchBar *>();
  QVERIFY(bar);
  bar->setFocus();

  bar->setText(QStringLiteral("f"));
  QVERIFY(bar->inlineCompletionSuffix().isEmpty());
  bar->setText(QStringLiteral("F"));
  QCOMPARE(bar->inlineCompletionSuffix(), QStringLiteral("irst"));
  QTest::keyClick(bar, Qt::Key_Tab);
  QCOMPARE(bar->text(), QStringLiteral("First"));

  bar->setText(QStringLiteral("n"));
  QVERIFY(bar->inlineCompletionSuffix().isEmpty());
  bar->setText(QStringLiteral("no"));
  QCOMPARE(bar->inlineCompletionSuffix(), QStringLiteral("t:"));
  QTest::keyClick(bar, Qt::Key_Tab);
  QCOMPARE(bar->text(), QStringLiteral("not:"));
}

QTEST_MAIN(ShortcutsTest)
#include "shortcuts_test.moc"
