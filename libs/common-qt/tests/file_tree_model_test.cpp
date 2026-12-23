#include <common-qt/file_tree_model.h>

#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

class FileTreeModelTest : public QObject {
  Q_OBJECT

private slots:
  void rebuildMaintainsTreeModelInvariants();
};

void FileTreeModelTest::rebuildMaintainsTreeModelInvariants() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString album = directory.filePath(QStringLiteral("Album"));
  const QString nested = QDir(album).filePath(QStringLiteral("Disc 1"));
  QVERIFY(QDir().mkpath(nested));
  for (const QString &path : {QDir(album).filePath(QStringLiteral("cover.jpg")),
                              QDir(nested).filePath(QStringLiteral("track.flac"))}) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("x") == 1);
  }

  CommonUi::FileTreeModel model;
  QAbstractItemModelTester tester(&model);
  model.rebuild({directory.path()}, {});
  QCOMPARE(model.rowCount(), 1);
  const QModelIndex root = model.index(0, 0);
  QVERIFY(root.isValid());
  QCOMPARE(model.rowCount(root), 1);
  const QModelIndex albumIndex = model.index(0, 0, root);
  QCOMPARE(model.rowCount(albumIndex), 2);

  CommonUi::FileTreeBuildOptions options;
  options.isTargetFile = [](const QFileInfo &info) {
    return info.suffix() == QStringLiteral("flac");
  };
  model.rebuild({directory.path()}, options);
  QCOMPARE(model.rowCount(), 1);
  const QModelIndex filteredRoot = model.index(0, 0);
  QCOMPARE(model.rowCount(filteredRoot), 1);
  const QModelIndex filteredAlbum = model.index(0, 0, filteredRoot);
  QCOMPARE(model.rowCount(filteredAlbum), 1);
  const QModelIndex disc = model.index(0, 0, filteredAlbum);
  QCOMPARE(model.rowCount(disc), 1);
  QCOMPARE(model.index(0, 0, disc).data().toString(), QStringLiteral("track.flac"));

  model.rebuild({}, options);
  QCOMPARE(model.rowCount(), 0);
}

QTEST_GUILESS_MAIN(FileTreeModelTest)
#include "file_tree_model_test.moc"
