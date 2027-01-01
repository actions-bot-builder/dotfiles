#include "cliplistmodel.h"
#include "mainwindow.h"

#include <common-qt/widgets.h>
#include <QtTest>

class PinTest : public QObject {
  Q_OBJECT

private slots:
  void init();
  void cleanup();
  void pinnedEntriesShowMostRecentFirst();
  void pinFailureLeavesMemoryAndDiskUnchanged();
  void undoRedoPinsAndUnpinsOnDisk();
  void ctrlZAndCtrlShiftZUndoRedoPin();
  void deletingPinnedEntryRemovesItsPinFile();

private:
  QListView *listView() const { return m_browser->findChild<QListView *>(); }
  QCheckBox *pinnedFilterButton() const {
    return m_browser->findChild<QCheckBox *>("pinnedFilterButton");
  }
  QPushButton *deleteButton() const {
    return m_browser->findChild<QPushButton *>("deleteButton");
  }
  ClipListModel *listModel() const {
    return qobject_cast<ClipListModel *>(listView()->model());
  }

  std::unique_ptr<QTemporaryDir> m_pinDir;
  QByteArray m_previousPinDir;
  ClipHistBrowser *m_browser = nullptr;
};

void PinTest::init() {
  m_pinDir = std::make_unique<QTemporaryDir>();
  QVERIFY(m_pinDir->isValid());
  m_previousPinDir = qgetenv("CLIPHIST_GUI_PIN_DIR");
  qputenv("CLIPHIST_GUI_PIN_DIR", m_pinDir->path().toUtf8());

  m_browser = new ClipHistBrowser();
  m_browser->show();
  m_browser->activateWindow();
  QVERIFY(QTest::qWaitForWindowActive(m_browser));

  QVERIFY(listView());
  QVERIFY(pinnedFilterButton());
  QVERIFY(deleteButton());
  QVERIFY(listModel());

  QTRY_COMPARE_WITH_TIMEOUT(listView()->model()->rowCount(), 3, 10000);
}

void PinTest::cleanup() {
  delete m_browser;
  m_browser = nullptr;

  if (m_previousPinDir.isNull()) {
    qunsetenv("CLIPHIST_GUI_PIN_DIR");
  } else {
    qputenv("CLIPHIST_GUI_PIN_DIR", m_previousPinDir);
  }
  m_pinDir.reset();
}

void PinTest::pinnedEntriesShowMostRecentFirst() {
  auto *model = listModel();
  QVERIFY(model->entryAt(0));
  QVERIFY(model->entryAt(1));
  const ClipEntry first = *model->entryAt(0);
  const ClipEntry second = *model->entryAt(1);

  m_browser->pinEntry(first);
  const qint64 startMs = QDateTime::currentDateTimeUtc().toMSecsSinceEpoch();
  while (QDateTime::currentDateTimeUtc().toMSecsSinceEpoch() <= startMs) {
    QThread::msleep(1);
  }
  m_browser->pinEntry(second);

  m_browser->loadPinsFromDisk();
  model->setPinnedOnly(true);

  QCOMPARE(model->rowCount(), 2);
  QCOMPARE(model->entryAt(0)->entryId, second.entryId);
  QCOMPARE(model->entryAt(1)->entryId, first.entryId);
}

void PinTest::pinFailureLeavesMemoryAndDiskUnchanged() {
  QCOMPARE(listModel()->rowCount(), 3);

  const std::optional<ClipEntry> entry = listModel()->entryAt(0);
  QVERIFY(entry);
  const QString id = entry->entryId;
  const QString pinPath = m_pinDir->filePath(QString::fromUtf8(QUrl::toPercentEncoding(id)) + ".json");
  // QSaveFile cannot replace a directory, even when CI runs as root.
  QVERIFY(QDir().mkpath(pinPath));

  QVERIFY(!m_browser->pinEntry(*entry));
  QVERIFY(!m_browser->isPinned(id));
  QVERIFY(!listModel()->index(0, 0).data(ClipListModel::IsPinnedRole).toBool());
  QVERIFY(QFileInfo(pinPath).isDir());
  QVERIFY(QDir(m_pinDir->path()).entryList(QDir::Files | QDir::Hidden).isEmpty());
}

void PinTest::undoRedoPinsAndUnpinsOnDisk() {
  auto *model = listModel();
  QVERIFY(model->entryAt(0));
  const QString id = model->entryAt(0)->entryId;
  const QString pinFile = m_browser->pinDir() + "/" +
                          QString::fromUtf8(QUrl::toPercentEncoding(id)) +
                          ".json";
  QVERIFY(!QFile::exists(pinFile));

  m_browser->toggleCurrentPinned();
  QVERIFY(m_browser->isPinned(id));
  QVERIFY(QFile::exists(pinFile));

  m_browser->undoStack()->undo();
  QVERIFY(!m_browser->isPinned(id));
  QVERIFY(!QFile::exists(pinFile));
  QVERIFY(!model->index(0, 0).data(ClipListModel::IsPinnedRole).toBool());

  m_browser->undoStack()->redo();
  QVERIFY(m_browser->isPinned(id));
  QVERIFY(QFile::exists(pinFile));

  const int depth = m_browser->undoStack()->count();
  pinnedFilterButton()->setChecked(true);
  QCOMPARE(m_browser->undoStack()->count(), depth);
}

void PinTest::ctrlZAndCtrlShiftZUndoRedoPin() {
  auto *model = listModel();
  auto *list = listView();
  QVERIFY(model->entryAt(0));
  const QString id = model->entryAt(0)->entryId;
  const QString pinFile = m_browser->pinDir() + "/" +
                          QString::fromUtf8(QUrl::toPercentEncoding(id)) +
                          ".json";
  QVERIFY(!QFile::exists(pinFile));

  list->setFocus();
  QApplication::processEvents();
  QTest::keyClick(list, Qt::Key_P, Qt::ControlModifier);
  QVERIFY(m_browser->isPinned(id));
  QVERIFY(QFile::exists(pinFile));

  QTest::keyClick(list, Qt::Key_Z, Qt::ControlModifier);
  QVERIFY(!m_browser->isPinned(id));
  QVERIFY(!QFile::exists(pinFile));
  QVERIFY(!model->index(0, 0).data(ClipListModel::IsPinnedRole).toBool());

  QTest::keyClick(list, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
  QVERIFY(m_browser->isPinned(id));
  QVERIFY(QFile::exists(pinFile));
}

void PinTest::deletingPinnedEntryRemovesItsPinFile() {
  auto *model = listModel();
  const ClipEntry first = *model->entryAt(0);
  const QString pinFile = m_browser->pinDir() + "/" +
                          QString::fromUtf8(QUrl::toPercentEncoding(first.entryId)) +
                          ".json";

  QVERIFY(m_browser->pinEntry(first));
  QVERIFY(m_browser->isPinned(first.entryId));
  QVERIFY(QFile::exists(pinFile));

  listView()->setCurrentIndex(model->index(0, 0));
  deleteButton()->click();
  deleteButton()->click();

  // The delete subprocess runs asynchronously; the model settles when it exits.
  QTRY_COMPARE(model->rowCount(), 2);
  QVERIFY(!m_browser->isPinned(first.entryId));
  QVERIFY(!QFile::exists(pinFile));

  pinnedFilterButton()->setChecked(true);
  QCOMPARE(model->rowCount(), 0);
}

QTEST_MAIN(PinTest)
#include "pin_test.moc"
