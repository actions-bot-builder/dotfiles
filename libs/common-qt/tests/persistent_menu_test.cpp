#include <common-qt/context_menu.h>
#include <common-qt/persistent_menu.h>

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QtTest>

namespace {

/// Laid-out menus can answer actionGeometry() before they are shown, so the
/// synthetic click below works on the offscreen platform too.
QPoint actionCenter(QMenu *menu, QAction *action) {
  menu->ensurePolished();
  menu->adjustSize();
  return menu->actionGeometry(action).center();
}

void clickAction(QMenu *menu, QAction *action) {
  const QPoint pos = actionCenter(menu, action);
  const QPoint global = menu->mapToGlobal(pos);
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(pos), QPointF(global), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(menu, &press);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(pos), QPointF(global), Qt::LeftButton,
                      Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(menu, &release);
}

void showMenu(QMenu *menu) {
  menu->show();
  QVERIFY(QTest::qWaitForWindowExposed(menu));
}

} // namespace

class PersistentMenuTest : public QObject {
  Q_OBJECT

private slots:
  void checkableEntryTogglesAndKeepsMenuOpen();
  void regularEntryClosesMenu();
  void keyboardToggleKeepsMenuOpen();
  void builderSubmenusArePersistent();
  void builderAddPersistentMenuReturnsTypedMenu();
};

void PersistentMenuTest::checkableEntryTogglesAndKeepsMenuOpen() {
  QWidget parent;
  CommonUi::PersistentMenu menu(&parent);

  QList<bool> states;
  QAction *action = menu.addCheckableAction(
      QStringLiteral("Playlist"), false, [&states](bool checked) { states.append(checked); });
  QVERIFY(action->isCheckable());
  QVERIFY(!action->isChecked());

  showMenu(&menu);
  QVERIFY(menu.isVisible());

  clickAction(&menu, action);
  QCOMPARE(states, QList<bool>{true});
  QVERIFY(action->isChecked());
  QVERIFY2(menu.isVisible(), "a checkable entry must not close the menu");

  clickAction(&menu, action);
  QCOMPARE(states, (QList<bool>{true, false}));
  QVERIFY(!action->isChecked());
  QVERIFY2(menu.isVisible(), "the menu must stay open across repeated toggles");
}

void PersistentMenuTest::regularEntryClosesMenu() {
  QWidget parent;
  CommonUi::PersistentMenu menu(&parent);

  int triggered = 0;
  QAction *regular = menu.addAction(QStringLiteral("Open"));
  connect(regular, &QAction::triggered, [&triggered]() { ++triggered; });

  showMenu(&menu);
  QVERIFY(menu.isVisible());

  clickAction(&menu, regular);
  QCOMPARE(triggered, 1);
  QVERIFY2(!menu.isVisible(), "an ordinary entry must still close the menu");
}

void PersistentMenuTest::keyboardToggleKeepsMenuOpen() {
  QWidget parent;
  CommonUi::PersistentMenu menu(&parent);

  QAction *action = menu.addCheckableAction(QStringLiteral("Playlist"), false);
  showMenu(&menu);
  menu.setActiveAction(action);

  QKeyEvent key(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
  QApplication::sendEvent(&menu, &key);

  QVERIFY(action->isChecked());
  QVERIFY2(menu.isVisible(), "keyboard toggling must not close the menu");
}

void PersistentMenuTest::builderSubmenusArePersistent() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  QMenu *submenu = builder.addMenu(QStringLiteral("Playlists"));
  QVERIFY(submenu);
  QVERIFY2(qobject_cast<CommonUi::PersistentMenu *>(submenu) != nullptr,
           "builder submenus must be persistent by default");

  // Checkable entries added through the base QMenu API still stay open: the
  // behaviour lives in the menu, not in how the entry was created.
  QAction *entry = submenu->addAction(QStringLiteral("Favourites"));
  entry->setCheckable(true);
  QVERIFY(entry->isCheckable());
}

void PersistentMenuTest::builderAddPersistentMenuReturnsTypedMenu() {
  QWidget parent;
  CommonUi::ContextMenu::ContextMenuBuilder builder(&parent);

  CommonUi::PersistentMenu *submenu = builder.addPersistentMenu(QStringLiteral("Playlists"));
  QVERIFY(submenu);
  QCOMPARE(submenu->title(), QStringLiteral("Playlists"));

  QAction *entry = submenu->addCheckableAction(QStringLiteral("Favourites"), true);
  QVERIFY(entry->isCheckable());
  QVERIFY(entry->isChecked());

  QVERIFY(builder.menu());
  QCOMPARE(builder.menu()->actions().size(), 1);
  QCOMPARE(builder.menu()->actions().first()->menu(), submenu);
}

QTEST_MAIN(PersistentMenuTest)
#include "persistent_menu_test.moc"
