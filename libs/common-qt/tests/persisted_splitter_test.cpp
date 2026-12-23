#include <common-qt/json_store.h>
#include <common-qt/persisted_splitter.h>

#include "test_environment.h"

#include <QJsonObject>
#include <QWidget>
#include <QtTest>

namespace {

void showSplitter(QWidget *splitter) {
  splitter->resize(400, 200);
  splitter->show();
  QVERIFY(QTest::qWaitForWindowExposed(splitter));
}

} // namespace

class PersistedSplitterTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void savesAndRestoresSizes();
  void destroyingUnmovedSplitterPreservesSavedState();
  void defaultsApplyWithoutSavedState();
  void keysAreIndependent();
};

void PersistedSplitterTest::savesAndRestoresSizes() {
  const QString app = QStringLiteral("common-qt-persisted-splitter-test");
  const QString path =
      CommonUi::JsonStore::hostConfigPath(app, QStringLiteral("splitter_layout.json"));
  QFile::remove(path);

  QList<int> movedSizes;
  {
    CommonUi::PersistedSplitter splitter(Qt::Horizontal);
    splitter.addWidget(new QWidget);
    splitter.addWidget(new QWidget);
    splitter.setDefaultSizes({80, 320});
    splitter.enablePersistence(app, QStringLiteral("main"));
    showSplitter(&splitter);
    splitter.setSizes({160, 240});
    movedSizes = splitter.sizes();
    splitter.saveLayout();
  }

  QVERIFY(CommonUi::JsonStore::read(path).contains(QStringLiteral("main")));

  {
    CommonUi::PersistedSplitter splitter(Qt::Horizontal);
    splitter.addWidget(new QWidget);
    splitter.addWidget(new QWidget);
    splitter.setDefaultSizes({80, 320});
    splitter.enablePersistence(app, QStringLiteral("main"));
    showSplitter(&splitter);
    QCOMPARE(splitter.sizes(), movedSizes);
    QVERIFY(movedSizes.at(0) < movedSizes.at(1));
  }
}

void PersistedSplitterTest::destroyingUnmovedSplitterPreservesSavedState() {
  const QString app = QStringLiteral("common-qt-persisted-splitter-unshown");
  const QString path =
      CommonUi::JsonStore::hostConfigPath(app, QStringLiteral("splitter_layout.json"));
  const QJsonArray savedSizes{120, 280};
  QVERIFY(CommonUi::JsonStore::write(path,
                                     QJsonObject{{QStringLiteral("main"), savedSizes}}));

  {
    CommonUi::PersistedSplitter splitter(Qt::Horizontal);
    splitter.addWidget(new QWidget);
    splitter.addWidget(new QWidget);
    splitter.enablePersistence(app, QStringLiteral("main"));
  }

  QCOMPARE(CommonUi::JsonStore::read(path).value(QStringLiteral("main")).toArray(), savedSizes);
}

void PersistedSplitterTest::defaultsApplyWithoutSavedState() {
  QList<int> defaultSizes;
  {
    CommonUi::PersistedSplitter splitter(Qt::Horizontal);
    splitter.addWidget(new QWidget);
    splitter.addWidget(new QWidget);
    splitter.setDefaultSizes({120, 280});
    splitter.enablePersistence(QStringLiteral("common-qt-persisted-splitter-no-state"));
    showSplitter(&splitter);
    defaultSizes = splitter.sizes();
  }

  CommonUi::PersistedSplitter splitter(Qt::Horizontal);
  splitter.addWidget(new QWidget);
  splitter.addWidget(new QWidget);
  splitter.setDefaultSizes({120, 280});
  splitter.enablePersistence(QStringLiteral("common-qt-persisted-splitter-no-state"));
  showSplitter(&splitter);
  QCOMPARE(splitter.sizes(), defaultSizes);
}

void PersistedSplitterTest::keysAreIndependent() {
  const QString app = QStringLiteral("common-qt-persisted-splitter-keys");
  const QString path =
      CommonUi::JsonStore::hostConfigPath(app, QStringLiteral("splitter_layout.json"));
  QFile::remove(path);

  QList<int> firstSizes;
  QList<int> secondSizes;
  {
    CommonUi::PersistedSplitter first(Qt::Horizontal);
    first.addWidget(new QWidget);
    first.addWidget(new QWidget);
    first.enablePersistence(app, QStringLiteral("first"));
    showSplitter(&first);
    first.setSizes({100, 300});
    firstSizes = first.sizes();
    first.saveLayout();

    CommonUi::PersistedSplitter second(Qt::Horizontal);
    second.addWidget(new QWidget);
    second.addWidget(new QWidget);
    second.enablePersistence(app, QStringLiteral("second"));
    showSplitter(&second);
    second.setSizes({250, 150});
    secondSizes = second.sizes();
    second.saveLayout();
  }

  {
    CommonUi::PersistedSplitter first(Qt::Horizontal);
    first.addWidget(new QWidget);
    first.addWidget(new QWidget);
    first.enablePersistence(app, QStringLiteral("first"));
    showSplitter(&first);
    QCOMPARE(first.sizes(), firstSizes);
  }
  {
    CommonUi::PersistedSplitter second(Qt::Horizontal);
    second.addWidget(new QWidget);
    second.addWidget(new QWidget);
    second.enablePersistence(app, QStringLiteral("second"));
    showSplitter(&second);
    QCOMPARE(second.sizes(), secondSizes);
  }
}

QTEST_MAIN(PersistedSplitterTest)
#include "persisted_splitter_test.moc"
