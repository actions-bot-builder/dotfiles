#include <common-qt/json_store.h>
#include <common-qt/master_detail_view.h>
#include <common-qt/multi_token_filter_proxy_model.h>
#include <common-qt/search_bar.h>
#include <common-qt/search_line_edit.h>
#include <common-qt/splitter.h>

#include "test_environment.h"

#include <common-qt/widgets.h>
#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QtTest>

class MasterDetailViewTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void filterIsDebouncedAndFlushable();
  void defaultPipelineFiltersMultiTokenModel();
  void detailWidgetIsInstalled();
  void repeatedSetModelKeepsSingleCurrentChangedConnection();
  void splitterStateIsPersistedPerHost();
  void splitterMarksTouchingViews();
  void searchWidgetsGetTheHandCursor();
  void searchFieldIsAPlainSearchBarByDefault();
};

void MasterDetailViewTest::filterIsDebouncedAndFlushable() {
  CommonUi::MasterDetailView view;
  QStandardItemModel model;
  model.appendRow(new QStandardItem(QStringLiteral("First")));
  view.setModel(&model);
  view.setFilterDebounceInterval(20);

  QSignalSpy filterSpy(&view, &CommonUi::MasterDetailView::filterChanged);

  view.searchEdit()->setText(QStringLiteral("fir"));
  view.searchEdit()->setText(QStringLiteral("first"));
  QTRY_COMPARE_WITH_TIMEOUT(filterSpy.count(), 1, 2000);
  QCOMPARE(filterSpy.takeFirst().at(0).toString(), QStringLiteral("first"));

  view.searchEdit()->setText(QStringLiteral("second"));
  QVERIFY(view.flushFilter());
  QCOMPARE(filterSpy.count(), 1);
  QCOMPARE(filterSpy.takeFirst().at(0).toString(), QStringLiteral("second"));
  QVERIFY(!view.flushFilter());
}

void MasterDetailViewTest::defaultPipelineFiltersMultiTokenModel() {
  CommonUi::MasterDetailView view;
  QStandardItemModel source;
  auto *row = new QStandardItem(QStringLiteral("hello world"));
  row->setData(QStringLiteral("hello world").toCaseFolded(), Qt::UserRole + 1);
  source.appendRow(row);

  CommonUi::MultiTokenFilterProxyModel proxy;
  proxy.setSourceModel(&source);
  QAbstractItemModelTester sourceTester(&source);
  QAbstractItemModelTester proxyTester(&proxy);
  proxy.setSearchRoles({Qt::UserRole + 1});

  view.setModel(&proxy);
  view.enableDefaultFilterPipeline(QStringLiteral("%1 of %2"));

  view.searchEdit()->setText(QStringLiteral("nope"));
  view.flushFilter();
  QCOMPARE(proxy.rowCount(), 0);

  view.searchEdit()->setText(QStringLiteral("hello"));
  view.flushFilter();
  QCOMPARE(proxy.rowCount(), 1);
}

void MasterDetailViewTest::detailWidgetIsInstalled() {
  CommonUi::MasterDetailView view;

  auto *detail = new QLabel(QStringLiteral("preview"));
  view.setDetailWidget(detail);
  QVERIFY(view.detailContainer()->isAncestorOf(detail));

  auto *filterButton = new QPushButton(QStringLiteral("Pinned"));
  view.addSearchWidget(filterButton);
  QVERIFY(view.searchEdit()->parentWidget()->isAncestorOf(filterButton));
}

void MasterDetailViewTest::repeatedSetModelKeepsSingleCurrentChangedConnection() {
  CommonUi::MasterDetailView view;
  QStandardItemModel model;
  model.appendRow(new QStandardItem(QStringLiteral("First")));
  model.appendRow(new QStandardItem(QStringLiteral("Second")));
  QSignalSpy currentChanged(&view, &CommonUi::MasterDetailView::currentChanged);

  view.setModel(&model);
  view.setModel(&model);
  view.listView()->setCurrentIndex(model.index(1, 0));

  QCOMPARE(currentChanged.count(), 1);
}

void MasterDetailViewTest::splitterStateIsPersistedPerHost() {
  const QString path = CommonUi::JsonStore::hostConfigPath(
      QStringLiteral("common-qt-master-detail-test"), QStringLiteral("master_detail.json"));
  QFile::remove(path);

  {
    CommonUi::MasterDetailView view;
    view.enableStatePersistence(QStringLiteral("common-qt-master-detail-test"),
                                QStringLiteral("main"));
    view.setInitialSplitterSizes({120, 340});
    view.resize(600, 400);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.splitter()->setSizes({140, 320});
    QApplication::processEvents();
  }

  const QJsonObject state = CommonUi::JsonStore::read(path);
  QVERIFY(state.contains(QStringLiteral("main")));
  QVERIFY(!state.value(QStringLiteral("main")).toArray().isEmpty());
}

void MasterDetailViewTest::splitterMarksTouchingViews() {
  CommonUi::GripSplitter splitter(Qt::Horizontal);

  auto *left = new QWidget;
  auto *leftLayout = new QVBoxLayout(left);
  leftLayout->setContentsMargins(0, 0, 0, 0);
  auto *list = new QListWidget(left);
  leftLayout->addWidget(list);
  splitter.addWidget(left);

  auto *right = new QWidget;
  auto *rightLayout = new QVBoxLayout(right);
  rightLayout->setContentsMargins(8, 8, 8, 8);
  auto *preview = new QPlainTextEdit(right);
  rightLayout->addWidget(preview);
  splitter.addWidget(right);

  splitter.resize(400, 240);
  splitter.show();
  QVERIFY(QTest::qWaitForWindowExposed(&splitter));

  QCOMPARE(CommonUi::splitterContactEdges(left), Qt::Edges(Qt::RightEdge));
  QCOMPARE(CommonUi::splitterContactEdges(list), Qt::Edges(Qt::RightEdge));
  QCOMPARE(CommonUi::splitterContactEdges(right), Qt::Edges(Qt::LeftEdge));
  QCOMPARE(CommonUi::splitterContactEdges(preview), Qt::Edges());
}

void MasterDetailViewTest::searchWidgetsGetTheHandCursor() {
  CommonUi::MasterDetailView view;

  auto *filterButton = new QPushButton(QStringLiteral("Filter tags"), &view);
  view.addSearchWidget(filterButton);
  QCOMPARE(filterButton->cursor().shape(), Qt::PointingHandCursor);

  // A cursor the caller picked deliberately survives being added.
  auto *closeButton = new QPushButton(QStringLiteral("Close"), &view);
  closeButton->setCursor(Qt::ForbiddenCursor);
  view.addSearchWidget(closeButton);
  QCOMPARE(closeButton->cursor().shape(), Qt::ForbiddenCursor);

  // Non-button widgets keep the arrow cursor.
  auto *label = new QLabel(QStringLiteral("Season:"), &view);
  view.addSearchWidget(label);
  QCOMPARE(label->cursor().shape(), Qt::ArrowCursor);
}

// The shared field must not add the help button or history suggestions on its
// own: only the apps that configure them should see them.
void MasterDetailViewTest::searchFieldIsAPlainSearchBarByDefault() {
  CommonUi::MasterDetailView view;
  QVERIFY(view.searchBar());
  QCOMPARE(view.searchEdit(), static_cast<CommonUi::SearchLineEdit *>(view.searchBar()));
  QVERIFY(view.searchBar()->grammarPrefixes().isEmpty());
  QVERIFY(!view.searchBar()->helpVisible());
  QVERIFY(!view.searchBar()->historyCompletionEnabled());
}

QTEST_MAIN(MasterDetailViewTest)
#include "master_detail_view_test.moc"
