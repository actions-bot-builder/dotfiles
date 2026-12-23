#include <common-qt/extended_selection.h>

#include <common-qt/widgets.h>
#include <QAbstractItemModelTester>
#include <QStringListModel>
#include <QtTest>


namespace {

QSet<QString> viewKeys(QListView &view, QStringListModel &model) {
  QSet<QString> keys;
  for (const QModelIndex &index : view.selectionModel()->selectedIndexes()) {
    keys.insert(model.data(index, Qt::DisplayRole).toString());
  }
  return keys;
}

struct SelectionFixture {
  QStringListModel model{{QStringLiteral("a"), QStringLiteral("b"),
                          QStringLiteral("c"), QStringLiteral("d"),
                          QStringLiteral("e")}};
  QAbstractItemModelTester modelTester{&model};
  QListView view;
  std::unique_ptr<CommonUi::ExtendedSelection> selection;

  explicit SelectionFixture(bool shown = false) {
    view.setModel(&model);
    view.setSelectionMode(QAbstractItemView::ExtendedSelection);
    view.resize(240, 260);
    selection = std::make_unique<CommonUi::ExtendedSelection>(
        &view, [this](const QModelIndex &index) {
          return model.data(index).toString();
        });
    if (shown) {
      view.show();
      QVERIFY(QTest::qWaitForWindowExposed(&view));
    }
  }

  QSet<QString> keys() { return viewKeys(view, model); }

  void clickRow(int row, Qt::KeyboardModifiers modifiers) {
    const QRect rect = view.visualRect(model.index(row, 0));
    QTest::mouseClick(view.viewport(), Qt::LeftButton, modifiers, rect.center());
    QCoreApplication::processEvents();
  }
};

const QSet<QString> kFirstAndThird = {QStringLiteral("a"), QStringLiteral("c")};

} // namespace

class ExtendedSelectionTest : public QObject {
  Q_OBJECT

private slots:
  void programmaticSelectionAndClear();
  void ctrlAndShiftClicksBuildOnPresetSelection();
  void selectionSurvivesModelReset();
  void selectionRewiresWhenViewModelChanges();
};

void ExtendedSelectionTest::programmaticSelectionAndClear() {
  SelectionFixture fixture;
  fixture.selection->setSelectedKeys({"a", "c"});

  QCOMPARE(fixture.keys(), kFirstAndThird);
  QCOMPARE(fixture.selection->selectedKeys(), kFirstAndThird);
  QCOMPARE(fixture.view.currentIndex().row(), 0);

  fixture.selection->clear();
  QVERIFY(fixture.selection->selectedKeys().isEmpty());
  QVERIFY(fixture.view.selectionModel()->selectedIndexes().isEmpty());
}

void ExtendedSelectionTest::ctrlAndShiftClicksBuildOnPresetSelection() {
  SelectionFixture fixture(/*shown=*/true);

  // A preset load must leave the selection model (and Shift anchor) usable
  // instead of priming a selection the next click wipes.
  fixture.selection->setSelectedKeys({"a", "c"});
  QCOMPARE(fixture.keys(), kFirstAndThird);

  fixture.clickRow(4, Qt::ControlModifier);
  QCOMPARE(fixture.keys(), QSet<QString>({"a", "c", "e"}));
  QCOMPARE(fixture.selection->selectedKeys(), QSet<QString>({"a", "c", "e"}));

  fixture.clickRow(4, Qt::ControlModifier);
  QCOMPARE(fixture.keys(), kFirstAndThird);

  fixture.clickRow(0, Qt::ControlModifier);
  QCOMPARE(fixture.keys(), QSet<QString>({"c"}));

  fixture.clickRow(2, Qt::ShiftModifier);
  QCOMPARE(fixture.keys(), QSet<QString>({"a", "b", "c"}));

  fixture.clickRow(4, Qt::NoModifier);
  QCOMPARE(fixture.keys(), QSet<QString>({"e"}));
  QCOMPARE(fixture.selection->selectedKeys(), QSet<QString>({"e"}));
}

void ExtendedSelectionTest::selectionSurvivesModelReset() {
  SelectionFixture fixture;
  fixture.selection->setSelectedKeys({"a", "c"});

  // Sorting or filtering resets the model; the app's selection must survive.
  fixture.model.setStringList({"c", "b", "a"});
  QCOMPARE(fixture.selection->selectedKeys(), kFirstAndThird);
  QCOMPARE(fixture.keys(), kFirstAndThird);

  // Keys whose rows no longer exist are kept for the app, while the view can
  // only show the rows that still do.
  fixture.model.setStringList({"a", "b"});
  QCOMPARE(fixture.selection->selectedKeys(), kFirstAndThird);
  QCOMPARE(fixture.keys(), QSet<QString>({"a"}));
}

void ExtendedSelectionTest::selectionRewiresWhenViewModelChanges() {
  QStringListModel first({QStringLiteral("a"), QStringLiteral("b")});
  QStringListModel second({QStringLiteral("b"), QStringLiteral("c")});
  QListView view;
  view.setModel(&first);
  CommonUi::ExtendedSelection selection(&view, [](const QModelIndex &index) {
    return index.data(Qt::DisplayRole).toString();
  });
  selection.setSelectedKeys({QStringLiteral("b")});

  view.setModel(&second);
  QTRY_COMPARE(view.selectionModel()->selectedIndexes().size(), 1);
  QCOMPARE(view.selectionModel()->selectedIndexes().first().data().toString(),
           QStringLiteral("b"));

  QSignalSpy changed(&selection, &CommonUi::ExtendedSelection::selectedKeysChanged);
  view.selectionModel()->select(second.index(1, 0), QItemSelectionModel::ClearAndSelect);
  QCOMPARE(selection.selectedKeys(), QSet<QString>{QStringLiteral("c")});
  QCOMPARE(changed.count(), 1);
}

QTEST_MAIN(ExtendedSelectionTest)
#include "extended_selection_test.moc"
