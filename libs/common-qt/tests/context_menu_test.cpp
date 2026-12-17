#include <common-qt/context_menu.h>

#include <common-qt/widgets.h>
#include <QtTest>

class ContextMenuTest : public QObject {
  Q_OBJECT

private slots:
  void builderAddsActionsAndRunsHandlers();
  void disabledActionStaysInert();
  void checkableActionStartsCheckedAndFires();
  void emptyPayloadsAddNoActions();
  void copyActionsFillTheClipboard();
  void standardActionsUseTheirLabelsAndShortcuts();
  void populateStandardFileActionsBuildsEachGroup();
  void populateWithoutAMenuIsANoop();
  void submenusHostTheirOwnEntries();
  void takeMenuHandsTheMenuToTheCaller();
  void scopedBuilderDoesNotLeaveMenusOnItsParent();
};

void ContextMenuTest::builderAddsActionsAndRunsHandlers() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  int calls = 0;
  QAction *action = builder.addAction(
      QStringLiteral("Do the thing"), [&calls]() { ++calls; },
      QKeySequence(QStringLiteral("Ctrl+T")));
  QVERIFY(action);
  QCOMPARE(action->text(), QStringLiteral("Do the thing"));
  QCOMPARE(action->shortcut(), QKeySequence(QStringLiteral("Ctrl+T")));
  QVERIFY(action->isEnabled());
  QVERIFY(!action->isSeparator());

  builder.addSeparator();
  QVERIFY(builder.addAction(QStringLiteral("Second"), []() {}));
  QVERIFY(builder.menu());
  QCOMPARE(builder.menu()->actions().size(), 3);

  action->trigger();
  QCOMPARE(calls, 1);
}

void ContextMenuTest::disabledActionStaysInert() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  int calls = 0;
  QAction *action = builder.addAction(
      QStringLiteral("Unavailable"), [&calls]() { ++calls; }, QKeySequence(), false);
  QVERIFY(!action->isEnabled());
  action->trigger();
  QCOMPARE(calls, 0);
}

void ContextMenuTest::checkableActionStartsCheckedAndFires() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  int calls = 0;
  QAction *action =
      builder.addCheckableAction(QStringLiteral("Show spoilers"), true, [&calls]() { ++calls; });
  QVERIFY(action->isCheckable());
  QVERIFY(action->isChecked());

  action->trigger();
  QCOMPARE(calls, 1);
  QVERIFY(!action->isChecked());
}

void ContextMenuTest::emptyPayloadsAddNoActions() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  QVERIFY(!builder.addCopyText(QString()));
  QVERIFY(!builder.addCopyPath(QString()));
  QVERIFY(!builder.addCopyUrl(QString()));
  QVERIFY(!builder.addOpenInBrowser(QString()));
  QVERIFY(!builder.addRevealInFileManager(QString()));

  QVERIFY(builder.isEmpty());
  QVERIFY(!builder.menu());
}

void ContextMenuTest::copyActionsFillTheClipboard() {
  CommonUi::ContextMenu::ContextMenuBuilder builder;

  QApplication::clipboard()->clear();
  QAction *copyText = builder.addCopyText(QStringLiteral("Some title"));
  QVERIFY(copyText);
  QCOMPARE(copyText->text(), QStringLiteral("Copy"));
  QVERIFY(copyText->shortcut().isEmpty());
  copyText->trigger();
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("Some title"));

  QAction *copyPath = builder.addCopyPath(QStringLiteral("/tmp/media.mkv"));
  QVERIFY(copyPath);
  QCOMPARE(copyPath->text(), QStringLiteral("Copy Full Path"));
  QCOMPARE(copyPath->shortcut(), QKeySequence(QStringLiteral("Ctrl+Alt+C")));
  copyPath->trigger();
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("/tmp/media.mkv"));

  QAction *copyUrl = builder.addCopyUrl(QStringLiteral("https://example.com/a"));
  QVERIFY(copyUrl);
  QCOMPARE(copyUrl->text(), QStringLiteral("Copy URL"));
  copyUrl->trigger();
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("https://example.com/a"));

  QAction *renamed = builder.addCopyText(QStringLiteral("raw"), QStringLiteral("Copy Title"));
  QCOMPARE(renamed->text(), QStringLiteral("Copy Title"));
}

void ContextMenuTest::standardActionsUseTheirLabelsAndShortcuts() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  // The browser and file-manager actions are asserted without triggering them:
  // they would hand a path to an external process.
  QAction *reveal = builder.addRevealInFileManager(QStringLiteral("/tmp/media.mkv"));
  QVERIFY(reveal);
  QCOMPARE(reveal->text(), QStringLiteral("Reveal in File Manager"));
  QCOMPARE(reveal->shortcut(), QKeySequence(Qt::Key_Space));

  QAction *browser = builder.addOpenInBrowser(QStringLiteral("https://example.com"));
  QVERIFY(browser);
  QCOMPARE(browser->text(), QStringLiteral("Open in Browser"));
}

void ContextMenuTest::populateStandardFileActionsBuildsEachGroup() {
  QMenu menu;
  const CommonUi::ContextMenu::StandardFileActions actions =
      CommonUi::ContextMenu::populateStandardFileActions(&menu, QStringLiteral("/tmp/media.mkv"),
                                                         QStringLiteral("https://example.com/x"));
  QVERIFY(actions.reveal);
  QVERIFY(actions.copyPath);
  QVERIFY(actions.openInBrowser);
  QCOMPARE(menu.actions().size(), 3);

  QMenu urlOnly;
  const CommonUi::ContextMenu::StandardFileActions urlActions =
      CommonUi::ContextMenu::populateStandardFileActions(&urlOnly, QString(),
                                                         QStringLiteral("https://example.com/y"));
  QVERIFY(!urlActions.reveal);
  QVERIFY(!urlActions.copyPath);
  QVERIFY(urlActions.openInBrowser);
  QCOMPARE(urlOnly.actions().size(), 1);

  QMenu empty;
  const CommonUi::ContextMenu::StandardFileActions none =
      CommonUi::ContextMenu::populateStandardFileActions(&empty, QString(), QString());
  QVERIFY(!none.reveal);
  QVERIFY(!none.copyPath);
  QVERIFY(!none.openInBrowser);
  QVERIFY(empty.actions().isEmpty());
}

void ContextMenuTest::populateWithoutAMenuIsANoop() {
  const CommonUi::ContextMenu::StandardFileActions actions =
      CommonUi::ContextMenu::populateStandardFileActions(nullptr, QStringLiteral("/tmp/media.mkv"),
                                                         QStringLiteral("https://example.com"));
  QVERIFY(!actions.reveal);
  QVERIFY(!actions.copyPath);
  QVERIFY(!actions.openInBrowser);

  QVERIFY(!CommonUi::ContextMenu::addCopyUrl(nullptr, QStringLiteral("https://example.com")));
  QVERIFY(!CommonUi::ContextMenu::addRevealInFileManager(nullptr, QStringLiteral("/tmp/file")));
}

void ContextMenuTest::submenusHostTheirOwnEntries() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  QMenu *playlists = builder.addMenu(QStringLiteral("Playlists"));
  QVERIFY(playlists);
  QCOMPARE(playlists->title(), QStringLiteral("Playlists"));
  QVERIFY(!builder.isEmpty());

  int calls = 0;
  QAction *entry = playlists->addAction(QStringLiteral("Favourites"));
  entry->setCheckable(true);
  QObject::connect(entry, &QAction::triggered, &parent, [&calls]() { ++calls; });
  entry->trigger();
  QCOMPARE(calls, 1);

  // The submenu is one entry of the parent menu, not a duplicate of its rows.
  QCOMPARE(builder.menu()->actions().size(), 1);
  QCOMPARE(builder.menu()->actions().first()->menu(), playlists);

  QPixmap pixmap(4, 4);
  pixmap.fill(Qt::blue);
  QMenu *withIcon = builder.addMenu(QIcon(pixmap), QStringLiteral("Open with"));
  QVERIFY(withIcon);
  QCOMPARE(withIcon->title(), QStringLiteral("Open with"));
  QVERIFY(!withIcon->icon().isNull());
  QCOMPARE(builder.menu()->actions().size(), 2);

  // A handed-over menu keeps its submenus attached.
  QMenu *taken = builder.takeMenu();
  QVERIFY(taken);
  QCOMPARE(taken->actions().size(), 2);
  QCOMPARE(taken->actions().first()->menu(), playlists);
}

void ContextMenuTest::takeMenuHandsTheMenuToTheCaller() {
  QWidget parent;
  QMenu *taken = nullptr;
  {
    CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);
    builder.addAction(QStringLiteral("Item"), []() {});
    taken = builder.takeMenu();
    QVERIFY(taken);
    QVERIFY(!builder.menu());
    QVERIFY(builder.isEmpty());
  }

  // The builder's destructor must not free a menu that was handed over.
  QVERIFY(taken);
  QCOMPARE(taken->actions().size(), 1);
  QCOMPARE(taken->actions().first()->text(), QStringLiteral("Item"));
}

void ContextMenuTest::scopedBuilderDoesNotLeaveMenusOnItsParent() {
  QWidget parent;
  QPointer<QAction> scoped;
  {
    CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);
    scoped = builder.addAction(QStringLiteral("Scoped"), []() {});
  }
  QVERIFY(scoped.isNull());

  auto *host = new QWidget;
  CommonUi::ContextMenu::ContextMenuBuilder builder(host);
  scoped = builder.addAction(QStringLiteral("Close window"), [host]() { delete host; });
  scoped->trigger();
  QVERIFY(scoped.isNull());
  QVERIFY(builder.isEmpty());
}

QTEST_MAIN(ContextMenuTest)
#include "context_menu_test.moc"
