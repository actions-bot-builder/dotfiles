#include <common-qt/audio_effects.h>
#include <common-qt/chromium_bookmarks.h>
#include <common-qt/async_video_frame_extractor.h>
#include <common-qt/code_view_dialog.h>
#include <common-qt/color_utils.h>
#include <common-qt/combo_box_delegate.h>
#include <common-qt/drag_auto_scroller.h>
#include <common-qt/equalizer_button.h>
#include <common-qt/equalizer_panel.h>
#include <common-qt/equalizer_presets.h>
#include <common-qt/lazy_file_tree_widget.h>
#include <common-qt/heatmap_grid_widget.h>
#include <common-qt/media_cli_utils.h>
#include <common-qt/media_filename_parser.h>
#include <common-qt/navigation_history.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/snapshot_undo_command.h>
#include <common-qt/tree_utils.h>

#include <common-qt/widgets.h>
#include <QComboBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QToolTip>
#include <QtTest>

#include <algorithm>

class NewComponentsTest : public QObject {
  Q_OBJECT

private slots:
  void snapshotSkipsThePushRedo();
  void snapshotCanApplyOnFirstRedo();
  void navigationTrimsForwardBranchAndCompares();
  void navigationDropsOldestEntries();
  void navigationShrinksLimitWithoutLosingCurrentEntry();
  void navigationMouseFilterUsesTheHostCallback();
  void lazyTreeLoadsFocusesAndChecks();
  void lazyTreeListsDirectorySymlinksAsLeaves();
  void lazyTreeDeletesAndMovesFocus();
  void treeUtilsFormatsAndCompilesPatterns();
  void mediaFilenameParserReadsSeasonEpisode();
  void mediaFilenameParserFindsReleaseEpisodesAndNextFile();
  void mediaFilenameParserParsesSeasonEpisode_data();
  void mediaFilenameParserParsesSeasonEpisode();
  void mediaFilenameParserExtractsShowTitle_data();
  void mediaFilenameParserExtractsShowTitle();
  void chromiumBookmarksConvertsDates();
  void colorUtilsParsesAndAdjusts();
  void mediaCliParsesChapters();
  void comboBoxDelegateSelectsAndCommitsValues();
  void comboBoxDelegateUsesPerRowOptionsAndCustomRole();
  void comboBoxActionMenuDoesNotClearValueWhenClosed();
  void comboBoxDelegateGeometryKeepsEditorOnScreen();
  void dragAutoScrollerScrollsAtBothEdges();
  void dragAutoScrollerStopsAwayFromEdgesAndOnLeave();
  void resizeGripUsesTotalDragDistance();
  void expandResizeGripRestoresConfiguredMinimum();
  void asyncVideoFrameExtractorCompletesAndCancels();
  void asyncVideoFrameExtractorRetriesAnEarlierSeek();
  void heatmapGridTransposesAndEmitsOriginalCoordinates();
  void heatmapGridPaintsDiagonalLine();
  void heatmapGridScrollsWhenTheShowOutgrowsTheViewport();
  void codeViewDialogCopiesAndCloses();
  void audioEffectsAndPresetsRoundTrip();
  void equalizerPanelAppliesPresetsAndOptions();
};

void NewComponentsTest::snapshotSkipsThePushRedo() {
  QUndoStack stack;
  QString state = QStringLiteral("after");
  QList<QString> applied;
  using Command = CommonUi::SnapshotUndoCommand<QString>;
  stack.push(new Command(
      QStringLiteral("before"), state, [&applied](const QString &value) { applied.append(value); },
      QStringLiteral("Edit")));
  QVERIFY(applied.isEmpty());
  stack.undo();
  QCOMPARE(applied, QStringList({QStringLiteral("before")}));
  stack.redo();
  QCOMPARE(applied, QStringList({QStringLiteral("before"), QStringLiteral("after")}));
}

void NewComponentsTest::snapshotCanApplyOnFirstRedo() {
  QUndoStack stack;
  QList<QString> applied;
  using Command = CommonUi::SnapshotUndoCommand<QString>;
  stack.push(new Command(
      QStringLiteral("before"), QStringLiteral("after"),
      [&applied](const QString &value) { applied.append(value); }, QStringLiteral("Edit"), {},
      true));
  QCOMPARE(applied, QStringList({QStringLiteral("after")}));
}

void NewComponentsTest::navigationTrimsForwardBranchAndCompares() {
  CommonUi::NavigationHistory<QString> history(10);
  history.setComparator([](const QString &left, const QString &right) {
    return left.compare(right, Qt::CaseInsensitive) == 0;
  });
  history.record(QStringLiteral("a"));
  history.record(QStringLiteral("A"));
  history.record(QStringLiteral("b"));
  QCOMPARE(history.history().size(), 2);
  QCOMPARE(history.goBack().value_or(QString()), QStringLiteral("a"));
  history.record(QStringLiteral("c"));
  QCOMPARE(history.history(), QStringList({QStringLiteral("a"), QStringLiteral("c")}));
  QVERIFY(!history.canGoForward());
}

void NewComponentsTest::navigationDropsOldestEntries() {
  CommonUi::NavigationHistory<int> history(2);
  history.record(1);
  history.record(2);
  history.record(3);
  QCOMPARE(history.history(), QList<int>({2, 3}));
  QVERIFY(history.canGoBack());
  QCOMPARE(history.goBack().value_or(0), 2);
}

void NewComponentsTest::navigationShrinksLimitWithoutLosingCurrentEntry() {
  CommonUi::NavigationHistory<int> history(3);
  history.record(1);
  history.record(2);
  history.record(3);
  QCOMPARE(history.goBack().value_or(0), 2);
  QCOMPARE(history.goBack().value_or(0), 1);

  history.setMaxEntries(1);

  QCOMPARE(history.history(), QList<int>({3}));
  QCOMPARE(history.currentIndex(), 0);
  QCOMPARE(history.current().value_or(0), 3);
  QVERIFY(!history.canGoBack());
  QVERIFY(!history.canGoForward());
}

void NewComponentsTest::navigationMouseFilterUsesTheHostCallback() {
  QWidget target;
  CommonUi::NavigationHistory<int> history;
  history.record(1);
  history.record(2);

  bool called = false;
  bool forwardSeen = true;
  history.installMouseFilter(&target, [&](bool forward) {
    called = true;
    forwardSeen = forward;
  });

  QMouseEvent press(QEvent::MouseButtonPress, QPointF(1, 1), QPointF(1, 1), Qt::BackButton,
                    Qt::BackButton, Qt::NoModifier);
  QApplication::sendEvent(&target, &press);
  QVERIFY(called);
  QVERIFY(!forwardSeen);
}

void NewComponentsTest::lazyTreeLoadsFocusesAndChecks() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString root = temp.path();
  QVERIFY(QDir(root).mkpath(QStringLiteral("folder")));
  const QString nested = root + QStringLiteral("/folder/nested.txt");
  QFile file(nested);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("x");
  file.close();

  CommonUi::LazyFileTreeWidget tree;
  tree.setCheckboxesEnabled(true);
  tree.setUncheckedPaths({nested});
  tree.setRootPath(root);

  QCOMPARE(tree.rootPaths(), QStringList({QDir::cleanPath(root)}));
  QVERIFY(tree.focusPath(nested));
  QCOMPARE(tree.currentPath(), QDir::cleanPath(nested));
  QVERIFY(tree.uncheckedPaths().contains(QDir::cleanPath(nested)));
  QVERIFY(!tree.checkedPaths().contains(QDir::cleanPath(nested)));

  tree.setPathChecked(nested, true);
  QVERIFY(tree.uncheckedPaths().isEmpty());
  QVERIFY(tree.checkedPaths().contains(QDir::cleanPath(nested)));
}

void NewComponentsTest::lazyTreeListsDirectorySymlinksAsLeaves() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString root = temp.path();
  const QString target = root + QStringLiteral("/target");
  QVERIFY(QDir().mkpath(target));
  QFile targetFile(target + QStringLiteral("/inside.txt"));
  QVERIFY(targetFile.open(QIODevice::WriteOnly));
  targetFile.write("x");
  targetFile.close();

  const QString symlink = root + QStringLiteral("/target-link");
  QVERIFY(QFile::link(target, symlink));
  QVERIFY(QFileInfo(symlink).isSymLink());

  const QList<CommonUi::DirectoryEntry> entries = CommonUi::TreeUtils::readDirectoryEntries(root);
  const auto entry = std::find_if(entries.cbegin(), entries.cend(), [&](const auto &candidate) {
    return candidate.path == symlink;
  });
  QVERIFY(entry != entries.cend());
  QVERIFY(!entry->isDir);
  QVERIFY(CommonUi::TreeUtils::readDirectoryEntries(symlink).isEmpty());

  CommonUi::LazyFileTreeWidget tree;
  tree.setRootPath(root);
  QCOMPARE(tree.topLevelItemCount(), 1);
  QTreeWidgetItem *linkItem = nullptr;
  QTreeWidgetItem *rootItem = tree.topLevelItem(0);
  for (int row = 0; row < rootItem->childCount(); ++row) {
    if (rootItem->child(row)->data(0, CommonUi::LazyFileTreeWidget::PathRole).toString() == symlink) {
      linkItem = rootItem->child(row);
      break;
    }
  }
  QVERIFY(linkItem);
  if (linkItem == nullptr)
    return;
  QVERIFY(!linkItem->data(0, CommonUi::LazyFileTreeWidget::IsDirRole).toBool());
  QVERIFY(linkItem->data(0, CommonUi::LazyFileTreeWidget::LoadedRole).toBool());
  QCOMPARE(linkItem->childCount(), 0);

  QVERIFY(tree.focusPath(symlink + QStringLiteral("/inside.txt")));
  QCOMPARE(tree.currentPath(), symlink);
  QCOMPARE(linkItem->childCount(), 0);
}

void NewComponentsTest::lazyTreeDeletesAndMovesFocus() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString root = temp.path();
  const QString first = root + QStringLiteral("/first.txt");
  const QString second = root + QStringLiteral("/second.txt");
  for (const QString &path : {first, second}) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
  }

  CommonUi::LazyFileTreeWidget tree;
  tree.setRootPath(root);
  tree.setDeleteConfirmation([](const QString &) { return true; });
  QVERIFY(tree.focusPath(first));
  QVERIFY(tree.deleteSelectedFile());
  QVERIFY(!QFileInfo::exists(first));
  QCOMPARE(tree.currentPath(), QDir::cleanPath(second));
}

void NewComponentsTest::treeUtilsFormatsAndCompilesPatterns() {
  const QString single = CommonUi::TreeUtils::buildAsciiTree(
      {{QStringLiteral("/tmp/file.txt"), false}});
  QVERIFY(single.contains(QStringLiteral("file.txt")));

  const QString tree = CommonUi::TreeUtils::buildAsciiTree(
      {{QStringLiteral("/a/b/file.txt"), false}, {QStringLiteral("/a/b/other"), true}});
  QVERIFY(tree.contains(QStringLiteral("file.txt")));
  QVERIFY(tree.contains(QStringLiteral("other")));
  QVERIFY(tree.contains(QStringLiteral("|--")) || tree.contains(QStringLiteral("`--")));

  const QStringList patterns = CommonUi::TreeUtils::buildIgnorePatterns(
      {QStringLiteral("/root")}, {QStringLiteral("/root/skip")});
  QCOMPARE(patterns, QStringList({QStringLiteral("skip/**/*")}));
}

void NewComponentsTest::mediaFilenameParserReadsSeasonEpisode() {
  const auto parsed = CommonUi::MediaFilenameParser::parseSeasonEpisode(
      QStringLiteral("Show.Name.S01E02.1080p.mkv"));
  QVERIFY(parsed.isValid());
  QCOMPARE(parsed.season, 1);
  QCOMPARE(parsed.episode, 2);
  QCOMPARE(parsed.code(), QStringLiteral("S01E02"));
  QCOMPARE(CommonUi::MediaFilenameParser::cleanTitle(QStringLiteral("Show.Name.(2024).[1080p]")),
           QStringLiteral("Show Name"));
  QVERIFY(CommonUi::MediaFilenameParser::isMediaFile(QStringLiteral("song.mp3")));
}

void NewComponentsTest::mediaFilenameParserFindsReleaseEpisodesAndNextFile() {
  using CommonUi::MediaFilenameParser::findNextEpisodeFile;
  using CommonUi::MediaFilenameParser::releaseEpisodeNumber;

  const std::optional<int> tagged =
      releaseEpisodeNumber(QStringLiteral("[DB] Show_-_01_(Dual Audio_10bit).mkv"));
  QVERIFY(tagged.has_value());
  QCOMPARE(*tagged, 1);
  QVERIFY(!releaseEpisodeNumber(QStringLiteral("Show - 00.mkv")).has_value());
  QVERIFY(!releaseEpisodeNumber(QStringLiteral("Blade Runner 2049.mkv")).has_value());

  const QString current = QStringLiteral("/media/Show/Season 2/Show - 02.mkv");
  const QString next = QStringLiteral("/media/Show/Season 2/Show - 03.mkv");
  const QStringList candidates = {
      QStringLiteral("/media/Show/Season 2/Show - 02.mkv"),
      QStringLiteral("/media/Show/Season 2/Show - 03.en.srt"),
      next,
      QStringLiteral("/media/Show/Season 2/Show - 04.mkv"),
  };
  QCOMPARE(findNextEpisodeFile(current, candidates), next);
  QCOMPARE(findNextEpisodeFile(QStringLiteral("/media/Show/Show - 00.mkv"),
                               {QStringLiteral("/media/Show/Show - 00.mkv"),
                                QStringLiteral("/media/Show/Show - 01.mkv")}),
           QStringLiteral("/media/Show/Show - 01.mkv"));
}

void NewComponentsTest::mediaFilenameParserParsesSeasonEpisode_data() {
  QTest::addColumn<QString>("path");
  QTest::addColumn<int>("expectedSeason");
  QTest::addColumn<int>("expectedEpisode");
  QTest::addColumn<bool>("expectedValid");
  QTest::addColumn<QString>("expectedCode");

  QTest::newRow("example-full-path")
      << QStringLiteral(
             "/mnt/example-volume/torrents/[KH] Example Series L S1+S2+S3+OVAs+Movie (BD 1080p) "
             "[Dual-Audio]/[Anime Time] Example Series L Season 03/[Anime Time] Example Series L "
             "Season 03 - 02.mkv")
      << 3 << 2 << true << QStringLiteral("S03E02");
  QTest::newRow("season-padded-dash-episode")
      << QStringLiteral("[Anime Time] Example Series L Season 03 - 02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-single-digit-dash-episode")
      << QStringLiteral("[Anime Time] Example Series L Season 3 - 02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-dot-dash-episode")
      << QStringLiteral("[Anime Time] Example Series L Season.03 - 02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-dot-dot-episode")
      << QStringLiteral("Date.A.Live.Season.03.02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-dot-hyphen-dot-episode")
      << QStringLiteral("Date.A.Live.Season.03.-.12.mkv") << 3 << 12 << true
      << QStringLiteral("S03E12");
  QTest::newRow("season-underscore-episode")
      << QStringLiteral("Example Series L Season 03_02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-en-dash-episode")
      << QStringLiteral("Example Series L Season 03 \u2013 02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-compact-dash-episode")
      << QStringLiteral("Example Series L Season03 - 02.mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-dash-versioned-episode")
      << QStringLiteral("Example Series L Season 03 - 02v2 [1080p].mkv") << 3 << 2 << true
      << QStringLiteral("S03E02");
  QTest::newRow("season-without-title")
      << QStringLiteral("Season 3 - 02.mkv") << 3 << 2 << true << QStringLiteral("S03E02");
  QTest::newRow("season-followed-by-1080p")
      << QStringLiteral("Example Series L Season 03 [1080p].mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-followed-by-720p")
      << QStringLiteral("Example Series L Season 03 [720p].mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-followed-by-year")
      << QStringLiteral("Example Series L Season 03 (2024).mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-followed-by-10bit")
      << QStringLiteral("Example Series L Season 03 - 10bit.mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-only")
      << QStringLiteral("Example Series L Season 03.mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-code-dash-episode")
      << QStringLiteral("[Anime Time] Example Series L S03 - 01.mkv") << 3 << 1 << true
      << QStringLiteral("S03E01");
  QTest::newRow("underscore-before-season-code")
      << QStringLiteral("Show_Name_S01E02.mkv") << 1 << 2 << true << QStringLiteral("S01E02");
  QTest::newRow("season-code-compact-episode")
      << QStringLiteral("Example Series L S03-03.mkv") << 3 << 3 << true << QStringLiteral("S03E03");
  QTest::newRow("season-code-dot-episode")
      << QStringLiteral("Date.A.Live.S03.04.mkv") << 3 << 4 << true << QStringLiteral("S03E04");
  QTest::newRow("season-code-followed-by-1080p")
      << QStringLiteral("Example Series L S03 [1080p].mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-code-followed-by-year")
      << QStringLiteral("Example Series L S03 (2024).mkv") << 0 << 0 << false << QString();
  QTest::newRow("season-code-followed-by-10bit")
      << QStringLiteral("Example Series L S03 - 10bit.mkv") << 0 << 0 << false << QString();
}

void NewComponentsTest::mediaFilenameParserParsesSeasonEpisode() {
  QFETCH(QString, path);
  QFETCH(int, expectedSeason);
  QFETCH(int, expectedEpisode);
  QFETCH(bool, expectedValid);
  QFETCH(QString, expectedCode);

  const CommonUi::SeasonEpisode parsed = CommonUi::MediaFilenameParser::parseSeasonEpisode(path);
  QCOMPARE(parsed.isValid(), expectedValid);
  QCOMPARE(parsed.season, expectedSeason);
  QCOMPARE(parsed.episode, expectedEpisode);
  QCOMPARE(parsed.code(), expectedCode);
}

void NewComponentsTest::mediaFilenameParserExtractsShowTitle_data() {
  QTest::addColumn<QString>("fileName");
  QTest::addColumn<QString>("expected");

  QTest::newRow("dotted release") << QStringLiteral("Example.Series.A.S02E06.1080p.mkv")
                                  << QStringLiteral("Example Series A");
  QTest::newRow("cross format") << QStringLiteral("/media/Show/Show 1x04.mkv")
                                 << QStringLiteral("Show");
  QTest::newRow("long form") << QStringLiteral("Show Season 3 Episode 2.mkv")
                              << QStringLiteral("Show");
  QTest::newRow("season dash episode")
      << QStringLiteral("[Anime Time] Example Series L Season 03 - 02.mkv")
      << QStringLiteral("Example Series L");
  QTest::newRow("season dot episode")
      << QStringLiteral("Example.Series.L.Season.03.02.mkv")
      << QStringLiteral("Example Series L");
  QTest::newRow("season code dash episode")
      << QStringLiteral("[Anime Time] Example Series L S03 - 01.mkv")
      << QStringLiteral("Example Series L");
  QTest::newRow("episode only") << QStringLiteral("Show E09.mkv") << QStringLiteral("Show");
  QTest::newRow("bare episode") << QStringLiteral("S01E02.mkv") << QString();
  QTest::newRow("generic episode") << QStringLiteral("Episode 3 (S01E03).mkv") << QString();
  QTest::newRow("movie") << QStringLiteral("Example Novel C Part Two.mkv") << QStringLiteral("Example Novel C 2");
}

void NewComponentsTest::mediaFilenameParserExtractsShowTitle() {
  QFETCH(QString, fileName);
  QFETCH(QString, expected);
  QCOMPARE(CommonUi::MediaFilenameParser::showTitle(fileName), expected);
}

void NewComponentsTest::chromiumBookmarksConvertsDates() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString path = temp.filePath(QStringLiteral("Bookmarks"));
  const QJsonObject url{{QStringLiteral("type"), QStringLiteral("url")},
                        {QStringLiteral("name"), QStringLiteral("Title")},
                        {QStringLiteral("url"), QStringLiteral("https://example.invalid")},
                        {QStringLiteral("date_added"), QStringLiteral("17000000000000000")},
                        {QStringLiteral("date_last_used"),
                         QStringLiteral("13435800000000000")},
                        {QStringLiteral("unmodifiable"), QStringLiteral("managed")}};
  const QJsonObject numericTimestamp{{QStringLiteral("type"), QStringLiteral("url")},
                                     {QStringLiteral("name"), QStringLiteral("Numeric")},
                                     {QStringLiteral("url"), QStringLiteral("https://numeric.invalid")},
                                     {QStringLiteral("id"), QStringLiteral("42")},
                                     {QStringLiteral("parent_id"), QStringLiteral("explicit-parent")},
                                     {QStringLiteral("date_added"), 1700000000000.0},
                                     {QStringLiteral("date_last_used"), QStringLiteral("bad")},
                                     {QStringLiteral("syncing"), false}};
  const QJsonObject invalidTimestamp{{QStringLiteral("type"), QStringLiteral("url")},
                                    {QStringLiteral("name"), QStringLiteral("Invalid")},
                                    {QStringLiteral("url"), QStringLiteral("https://invalid.invalid")},
                                    {QStringLiteral("date_added"), QStringLiteral("not-a-number")},
                                    {QStringLiteral("date_last_used"), 0.0}};
  const QJsonObject folder{{QStringLiteral("type"), QStringLiteral("folder")},
                           {QStringLiteral("name"), QStringLiteral("Folder")},
                           {QStringLiteral("id"), QStringLiteral("folder-id")},
                           {QStringLiteral("children"), QJsonArray{url, numericTimestamp,
                                                                     invalidTimestamp}}};
  const QJsonObject root{
      {QStringLiteral("roots"), QJsonObject{{QStringLiteral("bookmark_bar"), folder}}}};
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QJsonDocument(root).toJson());
  file.close();

  const QList<CommonUi::BookmarkItem> entries = CommonUi::ChromiumBookmarks::load(path);
  QCOMPARE(entries.size(), 3);
  QCOMPARE(entries.first().folderPath, QStringLiteral("Folder"));
  QCOMPARE(entries.first().dateAdded, qint64(5355526400000LL));
  QCOMPARE(entries.first().dateLastUsed, qint64(1791326400000LL));
  QCOMPARE(entries.first().parentId, QStringLiteral("folder-id"));
  QVERIFY(entries.first().unmodifiableKnown);
  QVERIFY(entries.first().unmodifiable);
  QCOMPARE(entries.at(1).dateAdded, qint64(1700000000000LL));
  QCOMPARE(entries.at(1).dateLastUsed, qint64(0));
  QCOMPARE(entries.at(1).parentId, QStringLiteral("explicit-parent"));
  QCOMPARE(entries.at(1).id, QStringLiteral("42"));
  QVERIFY(entries.at(1).syncingKnown);
  QVERIFY(!entries.at(1).syncing);
  QVERIFY(!entries.at(1).unmodifiableKnown);
  QCOMPARE(entries.at(2).dateAdded, qint64(0));
  QCOMPARE(entries.at(2).dateLastUsed, qint64(0));
  QVERIFY(!entries.at(2).syncingKnown);
  QVERIFY(!entries.at(2).unmodifiableKnown);
}

void NewComponentsTest::colorUtilsParsesAndAdjusts() {
  QCOMPARE(CommonUi::ColorUtils::parseHexColor(QStringLiteral("#ff5733"))->rgb(), 0xffff5733);
  QCOMPARE(CommonUi::ColorUtils::parseHexColor(QStringLiteral("0x12ab34"))->rgb(), 0xff12ab34);
  QVERIFY(!CommonUi::ColorUtils::parseHexColor(QStringLiteral("254A5E")).has_value());
  const auto rgba = CommonUi::ColorUtils::parseHexColor(QStringLiteral("#11223380"));
  QVERIFY(rgba.has_value());
  QCOMPARE(rgba->rgb(), 0xff112233);
  QCOMPARE(rgba->alpha(), 0x80);
  const auto shortRgba = CommonUi::ColorUtils::parseHexColor(QStringLiteral("#abcd"));
  QVERIFY(shortRgba.has_value());
  QCOMPARE(shortRgba->rgba(), 0xddaabbcc);
  QCOMPARE(CommonUi::ColorUtils::parseHexColor(QStringLiteral("0x11223380"))->alpha(), 0x80);
  QCOMPARE(CommonUi::ColorUtils::toHexString(QColor(QStringLiteral("#112233"))),
           QStringLiteral("#112233"));
  QCOMPARE(CommonUi::ColorUtils::toHexString(QColor(0x11, 0x22, 0x33, 0x80)),
           QStringLiteral("#11223380"));
  QCOMPARE(CommonUi::ColorUtils::toHexString(QColor()), QString());
  const auto roundTrip =
      CommonUi::ColorUtils::parseHexColor(CommonUi::ColorUtils::toHexString(QColor(1, 2, 3, 4)));
  QVERIFY(roundTrip.has_value());
  QCOMPARE(*roundTrip, QColor(1, 2, 3, 4));
  QCOMPARE(CommonUi::ColorUtils::accessibleTextColor(QColor(20, 20, 20)), QColor(Qt::white));
  QCOMPARE(CommonUi::ColorUtils::accessibleTextColor(QColor(240, 240, 240)), QColor(Qt::black));
  QCOMPARE(CommonUi::ColorUtils::lighten(QColor(0, 0, 0), 0.5), QColor(127, 127, 127));
  QCOMPARE(CommonUi::ColorUtils::darken(QColor(255, 255, 255), 0.5), QColor(127, 127, 127));
}

void NewComponentsTest::mediaCliParsesChapters() {
  const QByteArray json = R"json({
    "chapters": [
      {"start_time": "0.000000", "end_time": "10.5", "tags": {"title": "Opening"}},
      {"start_time": 10.5, "end_time": 20, "tags": {"title": "End Credits"}}
    ]
  })json";
  const QList<CommonUi::MediaChapter> chapters = CommonUi::MediaCli::parseChaptersJson(json);
  QCOMPARE(chapters.size(), 2);
  QCOMPARE(chapters.at(0).title, QStringLiteral("Opening"));
  QCOMPARE(chapters.at(1).startSeconds, 10.5);
  QVERIFY(CommonUi::MediaCli::isCreditsChapterTitle(chapters.at(1).title));
  QVERIFY(CommonUi::MediaCli::isInsideCreditsChapter(chapters, 15.0));
  QVERIFY(!CommonUi::MediaCli::isInsideCreditsChapter(chapters, 5.0));

  const QList<CommonUi::MediaChapter> withPreview = {
      {0.0, 10.5, QStringLiteral("Chapter 01")},
      {10.5, 20.0, QStringLiteral("ED")},
      {20.0, 25.0, QStringLiteral("Preview")},
  };
  QVERIFY(CommonUi::MediaCli::isInsideCreditsChapter(withPreview, 15.0));
  QVERIFY(CommonUi::MediaCli::isInsideCreditsChapter(withPreview, 22.0));
  QVERIFY(!CommonUi::MediaCli::isInsideCreditsChapter(withPreview, 5.0));
}

namespace {

QComboBox *editorFor(CommonUi::ComboBoxDelegate &delegate, QWidget *parent,
                     const QModelIndex &index) {
  QStyleOptionViewItem option;
  option.rect = QRect(0, 0, 100, 24);
  return qobject_cast<QComboBox *>(delegate.createEditor(parent, option, index));
}

void sendDragAt(QWidget *viewport, const QPoint &position) {
  static QMimeData mime;
  mime.setText(QStringLiteral("row"));
  QDragEnterEvent event(QPointF(position), Qt::MoveAction, &mime, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(viewport, &event);
}

} // namespace

void NewComponentsTest::comboBoxDelegateSelectsAndCommitsValues() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, QStringLiteral("Legacy"));

  CommonUi::ComboBoxDelegate delegate({QStringLiteral("A"), QStringLiteral("B")});
  QWidget parent;
  QComboBox *combo = editorFor(delegate, &parent, index);
  QVERIFY(combo);

  QCOMPARE(combo->count(), 3);
  QCOMPARE(combo->currentText(), QStringLiteral("Legacy"));

  QSignalSpy commitSpy(&delegate, &QAbstractItemDelegate::commitData);
  QSignalSpy closeSpy(&delegate, &QAbstractItemDelegate::closeEditor);
  emit combo->activated(1);
  QCOMPARE(commitSpy.count(), 1);
  QCOMPARE(closeSpy.count(), 1);

  combo->setCurrentIndex(1);
  delegate.setModelData(combo, &model, index);
  QCOMPARE(model.data(index).toString(), QStringLiteral("B"));

  model.setData(index, QStringLiteral("a"));
  delegate.setEditorData(combo, index);
  QCOMPARE(combo->currentText(), QStringLiteral("A"));
  QCOMPARE(combo->count(), 3);
}

void NewComponentsTest::comboBoxDelegateUsesPerRowOptionsAndCustomRole() {
  QStandardItemModel model(2, 1);
  model.setData(model.index(0, 0), QStringLiteral("Z"), Qt::UserRole);
  model.setData(model.index(1, 0), QStringLiteral("B"), Qt::UserRole);

  CommonUi::ComboBoxDelegate delegate([](const QModelIndex &index) {
    return index.row() == 0 ? QStringList({QStringLiteral("Z"), QStringLiteral("Y")})
                            : QStringList({QStringLiteral("A"), QStringLiteral("B")});
  });
  delegate.setValueRole(Qt::UserRole);

  QWidget parent;
  QComboBox *first = editorFor(delegate, &parent, model.index(0, 0));
  QComboBox *second = editorFor(delegate, &parent, model.index(1, 0));
  QVERIFY(first);
  QVERIFY(second);
  QCOMPARE(first->count(), 2);
  QCOMPARE(first->currentText(), QStringLiteral("Z"));
  QCOMPARE(second->count(), 2);
  QCOMPARE(second->currentText(), QStringLiteral("B"));

  second->setCurrentIndex(0);
  delegate.setModelData(second, &model, model.index(1, 0));
  QCOMPARE(model.data(model.index(1, 0), Qt::UserRole).toString(), QStringLiteral("A"));
}

void NewComponentsTest::comboBoxActionMenuDoesNotClearValueWhenClosed() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, QStringLiteral("Watching"));

  CommonUi::ComboBoxDelegate delegate({QStringLiteral("Watched"), QStringLiteral("Not watched")});
  delegate.setSelectionHandler([](const QModelIndex &, const QString &) {});
  QWidget parent;
  QComboBox *combo = editorFor(delegate, &parent, index);
  QVERIFY(combo);
  QCOMPARE(combo->currentIndex(), -1);

  delegate.setModelData(combo, &model, index);
  QCOMPARE(model.data(index).toString(), QStringLiteral("Watching"));
}

void NewComponentsTest::comboBoxDelegateGeometryKeepsEditorOnScreen() {
  QStandardItemModel model(1, 1);
  CommonUi::ComboBoxDelegate delegate({QStringLiteral("A")});
  QWidget parent;
  parent.resize(200, 80);

  QComboBox *combo = editorFor(delegate, &parent, model.index(0, 0));
  QVERIFY(combo);
  delegate.setMinimumEditorWidth(130);

  QStyleOptionViewItem option;
  option.rect = QRect(190, 10, 50, 20);
  delegate.updateEditorGeometry(combo, option, model.index(0, 0));

  QCOMPARE(combo->width(), 130);
  QCOMPARE(combo->x(), 66);
  QCOMPARE(combo->height(), 22);
  QCOMPARE(combo->view()->minimumWidth(), 130);
}

void NewComponentsTest::dragAutoScrollerScrollsAtBothEdges() {
  QListWidget view;
  view.setDragDropMode(QAbstractItemView::InternalMove);
  view.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  for (int row = 0; row < 200; ++row) {
    view.addItem(QStringLiteral("row %1").arg(row));
  }
  view.resize(120, 100);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  QScrollBar *bar = view.verticalScrollBar();
  QVERIFY(bar);
  QVERIFY(bar->maximum() > 40);
  QVERIFY(view.viewport()->height() > 40);

  auto *scroller = CommonUi::DragAutoScroller::install(&view);
  QVERIFY(scroller);
  QCOMPARE(CommonUi::DragAutoScroller::install(&view), scroller);
  QCOMPARE(CommonUi::DragAutoScroller::install(nullptr), nullptr);
  scroller->setEdgeMargin(20);
  scroller->setStep(10);
  scroller->setInterval(5);

  bar->setValue(bar->maximum() / 2);
  const int middle = bar->value();
  sendDragAt(view.viewport(), QPoint(10, 2));
  QTRY_VERIFY_WITH_TIMEOUT(bar->value() < middle, 200);

  bar->setValue(middle);
  sendDragAt(view.viewport(), QPoint(10, view.viewport()->height() - 2));
  QTRY_VERIFY_WITH_TIMEOUT(bar->value() > middle, 200);
}

void NewComponentsTest::dragAutoScrollerStopsAwayFromEdgesAndOnLeave() {
  QListWidget view;
  view.setDragDropMode(QAbstractItemView::InternalMove);
  view.setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
  for (int row = 0; row < 200; ++row) {
    view.addItem(QStringLiteral("row %1").arg(row));
  }
  view.resize(120, 100);
  view.show();
  QVERIFY(QTest::qWaitForWindowExposed(&view));

  auto *scroller = CommonUi::DragAutoScroller::install(&view);
  QVERIFY(scroller);
  scroller->setEdgeMargin(20);
  scroller->setStep(10);
  scroller->setInterval(5);

  QScrollBar *bar = view.verticalScrollBar();
  bar->setValue(bar->maximum() / 2);
  const int middle = bar->value();

  sendDragAt(view.viewport(), QPoint(10, view.viewport()->height() / 2));
  QTest::qWait(40);
  QCOMPARE(bar->value(), middle);

  sendDragAt(view.viewport(), QPoint(10, view.viewport()->height() - 2));
  QTRY_VERIFY_WITH_TIMEOUT(bar->value() > middle, 200);
  QCoreApplication::postEvent(view.viewport(), new QDragLeaveEvent);
  QCoreApplication::processEvents();
  const int afterLeave = bar->value();
  QTest::qWait(40);
  QCOMPARE(bar->value(), afterLeave);
}

void NewComponentsTest::resizeGripUsesTotalDragDistance() {
  CommonUi::ResizableTextEdit edit;
  edit.setEditorExpands(true);
  edit.setResizeWindowWithEditor(true);
  edit.resize(300, 200);
  edit.show();
  QVERIFY(QTest::qWaitForWindowExposed(&edit));

  auto *grip = edit.findChild<CommonUi::ResizeGripHandle *>();
  QVERIFY(grip);
  const int initialEditorHeight = edit.editor()->height();
  const int initialWindowHeight = edit.height();
  const QPoint startGlobal = grip->mapToGlobal(QPoint(4, 4));
  QMouseEvent press(QEvent::MouseButtonPress, QPointF(4, 4), QPointF(startGlobal), Qt::LeftButton,
                    Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &press);

  for (const int offset : {5, 13, 30}) {
    const QPoint global = startGlobal + QPoint(0, offset);
    const QPoint local = grip->mapFromGlobal(global);
    QMouseEvent move(QEvent::MouseMove, QPointF(local), QPointF(global), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(grip, &move);
    QApplication::processEvents();
  }

  QCOMPARE(edit.editor()->height(), initialEditorHeight + 30);
  QCOMPARE(edit.height(), initialWindowHeight + 30);

  const QPoint endGlobal = startGlobal + QPoint(0, 30);
  const QPoint endLocal = grip->mapFromGlobal(endGlobal);
  QMouseEvent release(QEvent::MouseButtonRelease, QPointF(endLocal), QPointF(endGlobal),
                      Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &release);

  const QPoint shrinkStart = grip->mapToGlobal(QPoint(4, 4));
  const QPoint shrinkLocal = grip->mapFromGlobal(shrinkStart);
  QMouseEvent shrinkPress(QEvent::MouseButtonPress, QPointF(shrinkLocal), QPointF(shrinkStart),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkPress);
  const QPoint shrinkGlobal = shrinkStart + QPoint(0, -30);
  QMouseEvent shrinkMove(QEvent::MouseMove, QPointF(grip->mapFromGlobal(shrinkGlobal)),
                         QPointF(shrinkGlobal), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkMove);
  QApplication::processEvents();
  QCOMPARE(edit.editor()->height(), initialEditorHeight);
  QCOMPARE(edit.height(), initialWindowHeight);
  QMouseEvent shrinkRelease(QEvent::MouseButtonRelease, QPointF(grip->mapFromGlobal(shrinkGlobal)),
                            QPointF(shrinkGlobal), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkRelease);
}

void NewComponentsTest::expandResizeGripRestoresConfiguredMinimum() {
  CommonUi::ResizableTextEdit edit;
  edit.setEditorHeight(70);
  edit.setEditorExpands(true);
  edit.resize(300, 200);
  edit.show();
  QVERIFY(QTest::qWaitForWindowExposed(&edit));

  auto *grip = edit.findChild<CommonUi::ResizeGripHandle *>();
  QVERIFY(grip);
  const int configuredMinimum = edit.editor()->minimumHeight();
  QVERIFY(configuredMinimum > 0);
  QVERIFY(edit.editor()->height() > configuredMinimum);

  const auto sendDrag = [&](QEvent::Type type, const QPoint &global, Qt::MouseButton button,
                            Qt::MouseButtons buttons) {
    QMouseEvent event(type, QPointF(grip->mapFromGlobal(global)), QPointF(global), button,
                      buttons, Qt::NoModifier);
    QApplication::sendEvent(grip, &event);
  };
  const QPoint startGlobal = grip->mapToGlobal(QPoint(4, 4));
  sendDrag(QEvent::MouseButtonPress, startGlobal, Qt::LeftButton, Qt::LeftButton);
  sendDrag(QEvent::MouseMove, startGlobal + QPoint(0, 30), Qt::NoButton, Qt::LeftButton);
  QCOMPARE(edit.editor()->minimumHeight(), configuredMinimum + 30);
  // Returning to the starting height restores the configured floor instead of
  // pinning the expanding editor to the height the parent layout stretched it
  // to during the drag.
  sendDrag(QEvent::MouseMove, startGlobal, Qt::NoButton, Qt::LeftButton);
  QCOMPARE(edit.editor()->minimumHeight(), configuredMinimum);
  sendDrag(QEvent::MouseButtonRelease, startGlobal, Qt::LeftButton, Qt::NoButton);
}

void NewComponentsTest::asyncVideoFrameExtractorCompletesAndCancels() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString binDir = temp.filePath(QStringLiteral("bin"));
  QVERIFY(QDir().mkpath(binDir));
  const QString imagePath = temp.filePath(QStringLiteral("frame.png"));
  QImage fixture(3, 2, QImage::Format_RGB32);
  fixture.fill(Qt::red);
  QVERIFY(fixture.save(imagePath));

  const QString fakeFfmpegPath = binDir + QStringLiteral("/ffmpeg");
  QFile fakeFfmpeg(fakeFfmpegPath);
  QVERIFY(fakeFfmpeg.open(QIODevice::WriteOnly));
  fakeFfmpeg.write("#!/bin/sh\nexec cat \"$ASYNC_VIDEO_FRAME_FIXTURE\"\n");
  fakeFfmpeg.close();
  QVERIFY(fakeFfmpeg.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
                                    QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther |
                                    QFile::ExeOther));

  const QByteArray oldPath = qgetenv("PATH");
  const QByteArray oldFixture = qgetenv("ASYNC_VIDEO_FRAME_FIXTURE");
  const bool hadFixture = qEnvironmentVariableIsSet("ASYNC_VIDEO_FRAME_FIXTURE");
  auto restoreEnvironment = qScopeGuard([&]() {
    qputenv("PATH", oldPath);
    if (hadFixture) {
      qputenv("ASYNC_VIDEO_FRAME_FIXTURE", oldFixture);
    } else {
      qunsetenv("ASYNC_VIDEO_FRAME_FIXTURE");
    }
  });
  qputenv("PATH", (binDir.toLocal8Bit() + ':' + oldPath));
  qputenv("ASYNC_VIDEO_FRAME_FIXTURE", imagePath.toLocal8Bit());

  CommonUi::AsyncVideoFrameExtractor extractor;
  QSignalSpy spy(&extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady);
  QVERIFY(spy.isValid());

  extractor.extractFrame(QStringLiteral("ignored-video.mkv"), 3.25, 320);
  extractor.cancel();
  QTest::qWait(30);
  QCOMPARE(spy.count(), 0);

  extractor.extractFrame(QStringLiteral("ignored-video.mkv"), 3.25, 320);
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
  QCOMPARE(spy.first().at(0).toString(), QStringLiteral("ignored-video.mkv"));
  QCOMPARE(spy.first().at(1).toDouble(), 3.25);
  QCOMPARE(spy.first().at(2).value<QImage>().size(), fixture.size());
}

void NewComponentsTest::asyncVideoFrameExtractorRetriesAnEarlierSeek() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString binDir = temp.filePath(QStringLiteral("bin"));
  QVERIFY(QDir().mkpath(binDir));
  const QString imagePath = temp.filePath(QStringLiteral("frame.png"));
  QImage fixture(4, 3, QImage::Format_RGB32);
  fixture.fill(Qt::blue);
  QVERIFY(fixture.save(imagePath));
  const QString seekLog = temp.filePath(QStringLiteral("seeks.log"));

  const QString fakeFfmpegPath = binDir + QStringLiteral("/ffmpeg");
  QFile fakeFfmpeg(fakeFfmpegPath);
  QVERIFY(fakeFfmpeg.open(QIODevice::WriteOnly));
  fakeFfmpeg.write(QStringLiteral("#!/bin/sh\n"
                                  "echo \"$5\" >> '%1'\n"
                                  "if [ -e '%2' ]; then exec cat \"$ASYNC_VIDEO_FRAME_FIXTURE\"; fi\n"
                                  "touch '%2'\n"
                                  "exit 0\n")
                       .arg(seekLog, temp.filePath(QStringLiteral("answered")))
                       .toUtf8());
  fakeFfmpeg.close();
  QVERIFY(fakeFfmpeg.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
                                    QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther |
                                    QFile::ExeOther));

  const QByteArray oldPath = qgetenv("PATH");
  const QByteArray oldFixture = qgetenv("ASYNC_VIDEO_FRAME_FIXTURE");
  const bool hadFixture = qEnvironmentVariableIsSet("ASYNC_VIDEO_FRAME_FIXTURE");
  auto restoreEnvironment = qScopeGuard([&]() {
    qputenv("PATH", oldPath);
    if (hadFixture) {
      qputenv("ASYNC_VIDEO_FRAME_FIXTURE", oldFixture);
    } else {
      qunsetenv("ASYNC_VIDEO_FRAME_FIXTURE");
    }
  });
  qputenv("PATH", (binDir.toLocal8Bit() + ':' + oldPath));
  qputenv("ASYNC_VIDEO_FRAME_FIXTURE", imagePath.toLocal8Bit());

  CommonUi::AsyncVideoFrameExtractor extractor;
  QSignalSpy spy(&extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady);
  QVERIFY(spy.isValid());

  extractor.extractFrame(QStringLiteral("ignored-video.mkv"), 1421.084, 320);
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 5000);
  QCOMPARE(spy.first().at(1).toDouble(), 1421.084);
  QCOMPARE(spy.first().at(2).value<QImage>().size(), fixture.size());

  QFile log(seekLog);
  QVERIFY(log.open(QIODevice::ReadOnly));
  const QStringList seeks =
      QString::fromUtf8(log.readAll()).split('\n', Qt::SkipEmptyParts);
  QVERIFY2(seeks.size() >= 2, qPrintable(seeks.join(QStringLiteral(", "))));
  QCOMPARE(seeks.first(), QStringLiteral("1421.084"));
  QVERIFY(qAbs(seeks.at(1).toDouble() - 1416.084) < 0.01);
}

void NewComponentsTest::heatmapGridTransposesAndEmitsOriginalCoordinates() {
  CommonUi::HeatmapGridWidget grid;
  const QVariant userData = QStringLiteral("episode-key");
  CommonUi::HeatmapGridWidget::Cell cell;
  cell.row = 1;
  cell.col = 0;
  cell.value = 7.5;
  cell.tooltip = QStringLiteral("Seven and a half");
  cell.userData = userData;
  // Keep the fill-color sample clear of glyph pixels.
  cell.displayText = QStringLiteral("");
  grid.setData({QStringLiteral("Season 1"), QStringLiteral("Season 2")},
               {QStringLiteral("Episode 1"), QStringLiteral("Episode 2")},
               {cell});
  grid.setTransposed(true);
  grid.resize(grid.sizeHint());
  grid.show();
  QApplication::processEvents();

  QSignalSpy clickSpy(&grid, &CommonUi::HeatmapGridWidget::cellClicked);
  QSignalSpy doubleClickSpy(&grid, &CommonUi::HeatmapGridWidget::cellDoubleClicked);
  QVERIFY(clickSpy.isValid());
  QVERIFY(doubleClickSpy.isValid());
  const QPoint transposedCell(grid.width() - 10, 40);
  grid.setColorRamp([](double) { return QColor(Qt::red); });
  QImage rendered(grid.size(), QImage::Format_ARGB32_Premultiplied);
  rendered.fill(Qt::transparent);
  grid.render(&rendered);
  // The row-header column is sized to its labels, so locate the right cell
  // from the widget width instead of assuming a fixed header width.
  const int rightCellLeft = grid.width() - 42;
  QCOMPARE(rendered.pixelColor(rightCellLeft + 6, 40), QColor(Qt::red));
  QVERIFY(qGray(rendered.pixel(rightCellLeft + 1, 45)) <
          qGray(rendered.pixel(rightCellLeft + 16, 45)));
  QTest::mouseMove(&grid, transposedCell);
  QCOMPARE(QToolTip::text(), QStringLiteral("Seven and a half"));
  QTest::mouseClick(&grid, Qt::LeftButton, Qt::NoModifier, transposedCell);
  QCOMPARE(clickSpy.count(), 1);
  QCOMPARE(clickSpy.first().at(0).toInt(), 1);
  QCOMPARE(clickSpy.first().at(1).toInt(), 0);
  QCOMPARE(clickSpy.first().at(2).toDouble(), 7.5);
  QCOMPARE(clickSpy.first().at(3).toString(), userData.toString());

  QTest::mouseDClick(&grid, Qt::LeftButton, Qt::NoModifier, transposedCell);
  QCOMPARE(doubleClickSpy.count(), 1);
  QCOMPARE(doubleClickSpy.first().at(0).toInt(), 1);
  QCOMPARE(doubleClickSpy.first().at(1).toInt(), 0);
}

void NewComponentsTest::heatmapGridPaintsDiagonalLine() {
  CommonUi::HeatmapGridWidget grid;
  CommonUi::HeatmapGridWidget::Cell cell;
  cell.row = 0;
  cell.col = 0;
  cell.displayText = QStringLiteral("");
  cell.textColor = QColor(Qt::white);
  grid.setData({QStringLiteral("Season 1")}, {QStringLiteral("Episode 1")}, {cell});
  grid.setColorRamp([](double) { return QColor(Qt::blue); });
  grid.resize(grid.sizeHint());
  grid.show();
  QApplication::processEvents();
  const QImage withoutLine = grid.grab().toImage();

  cell.diagonalLine = true;
  grid.setData({QStringLiteral("Season 1")}, {QStringLiteral("Episode 1")}, {cell});
  QApplication::processEvents();
  const QImage withLine = grid.grab().toImage();

  const int cellLeft = grid.width() - 42;
  const QPoint lineCenter(cellLeft + 19, 32 + 11);
  QVERIFY(withoutLine.pixelColor(lineCenter) != withLine.pixelColor(lineCenter));
}

void NewComponentsTest::heatmapGridScrollsWhenTheShowOutgrowsTheViewport() {
  auto *grid = new CommonUi::HeatmapGridWidget;
  QStringList seasons;
  for (int season = 1; season <= 25; ++season) {
    seasons.append(QStringLiteral("Season %1").arg(season));
  }
  QStringList episodes;
  for (int episode = 1; episode <= 30; ++episode) {
    episodes.append(QStringLiteral("Episode %1").arg(episode));
  }
  grid->setData(episodes, seasons, {});
  grid->setTransposed(true);

  QScrollArea area;
  area.setWidgetResizable(true);
  area.setWidget(grid);
  area.resize(320, 240);
  area.show();
  QVERIFY(QTest::qWaitForWindowExposed(&area));

  QVERIFY2(area.verticalScrollBar()->maximum() > 0,
           "rows past the viewport must scroll, not be clipped");
  QVERIFY2(area.horizontalScrollBar()->maximum() > 0,
           "columns past the viewport must scroll, not be clipped");
}

void NewComponentsTest::codeViewDialogCopiesAndCloses() {
  CommonUi::CodeViewDialog::showJson({{QStringLiteral("ok"), true}},
                                     QStringLiteral("Fixture JSON"));
  CommonUi::CodeViewDialog *dialog = nullptr;
  QTRY_VERIFY_WITH_TIMEOUT(([&]() {
                             const auto topLevelWidgets =
                                 QApplication::topLevelWidgets();
                             for (QWidget *widget : topLevelWidgets) {
                               if (widget->objectName() == QLatin1String("codeViewDialog")) {
                                 dialog = qobject_cast<CommonUi::CodeViewDialog *>(widget);
                                 return dialog != nullptr;
                               }
                             }
                             return false;
                           })(),
                           1000);
  QPointer<CommonUi::CodeViewDialog> guardedDialog(dialog);
  auto *text = dialog->findChild<QPlainTextEdit *>(QStringLiteral("codeViewText"));
  auto *copy = dialog->findChild<QPushButton *>(QStringLiteral("codeViewCopy"));
  auto *close = dialog->findChild<QPushButton *>(QStringLiteral("codeViewClose"));
  QVERIFY(text);
  QVERIFY(copy);
  QVERIFY(close);
  QVERIFY(text->toPlainText().contains(QStringLiteral("\"ok\": true")));

  copy->click();
  QCOMPARE(QApplication::clipboard()->text(), text->toPlainText());
  close->click();
  QTRY_VERIFY_WITH_TIMEOUT(guardedDialog.isNull(), 1000);
}

void NewComponentsTest::audioEffectsAndPresetsRoundTrip() {
  CommonUi::AudioEffects fx = CommonUi::AudioEffects::flat();
  QVERIFY(fx.isDefault());
  QVERIFY(fx.equalizerIsFlat());
  QVERIFY(!fx.hasPitchOrTempo());

  fx.gains[0] = 6.0;
  QVERIFY(!fx.isDefault());
  QVERIFY(!fx.equalizerIsFlat());
  QVERIFY(CommonUi::mpvAudioFilter(fx).contains(QStringLiteral("equalizer=frequency=60")));
  QVERIFY(CommonUi::renderAudioFilter(fx).contains(QStringLiteral("equalizer=frequency=60")));

  const QString appId = QStringLiteral("common-qt-eq-test");
  CommonUi::EqualizerPreset custom{QStringLiteral("WarmTest"), 1.5, fx.gains};
  QVERIFY(CommonUi::EqualizerPresets::save(custom, appId));
  QVERIFY(CommonUi::EqualizerPresets::contains(QStringLiteral("WarmTest"), appId));
  const QList<CommonUi::EqualizerPreset> loaded = CommonUi::EqualizerPresets::custom(appId);
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(loaded.first().preampDb, 1.5);
  QCOMPARE(loaded.first().gains.first(), 6.0);
}

void NewComponentsTest::equalizerPanelAppliesPresetsAndOptions() {
  CommonUi::EqualizerButton button;
  QVERIFY(!button.icon().isNull());
  button.setChangesPending(true);
  QVERIFY(button.changesPending());

  CommonUi::EqualizerPanel::Options compactOpts;
  compactOpts.showTempo = false;
  compactOpts.showPitch = false;
  compactOpts.showDownload = false;
  compactOpts.presetScope = QStringLiteral("common-qt-eq-panel-test");

  CommonUi::EqualizerPanel panel(CommonUi::AudioEffects::flat(), compactOpts);
  QVERIFY(!panel.findChild<QPushButton *>(QStringLiteral("equalizerTempoButton")));
  QVERIFY(!panel.findChild<QPushButton *>(QStringLiteral("equalizerPitchButton")));
  QVERIFY(!panel.findChild<QPushButton *>(QStringLiteral("equalizerDownload")));

  auto *combo = panel.findChild<QComboBox *>(QStringLiteral("equalizerPresetCombo"));
  auto *curve = panel.findChild<QWidget *>(QStringLiteral("equalizerCurveGraph"));
  auto *resetBtn = panel.findChild<QPushButton *>(QStringLiteral("equalizerReset"));
  QVERIFY(combo);
  QVERIFY(curve);
  QVERIFY(resetBtn);

  QSignalSpy changed(&panel, &CommonUi::EqualizerPanel::effectsChanged);
  const int danceIndex = combo->findText(QStringLiteral("Dance"));
  QVERIFY(danceIndex >= 0);
  emit combo->activated(danceIndex);
  QCOMPARE(changed.count(), 1);
  const QList<CommonUi::EqualizerPreset> presets = CommonUi::EqualizerPresets::builtIn();
  const auto dance = std::find_if(
      presets.cbegin(), presets.cend(),
      [](const CommonUi::EqualizerPreset &preset) { return preset.name == QLatin1String("Dance"); });
  QVERIFY(dance != presets.cend());
  QCOMPARE(panel.effects().gains, dance->gains);

  panel.resize(900, 400);
  panel.show();
  QTRY_VERIFY(curve->width() > 0);
  QTest::mouseClick(curve, Qt::LeftButton, Qt::NoModifier,
                    QPoint(curve->width() / 2, curve->height() / 4));
  QCOMPARE(changed.count(), 2);
  QVERIFY(panel.effects().gains != dance->gains);

  resetBtn->click();
  QCOMPARE(changed.count(), 3);
  QVERIFY(panel.effects().isDefault());
  QCOMPARE(combo->currentText(), QStringLiteral("Default"));
}

QTEST_MAIN(NewComponentsTest)
#include "new_components_test.moc"
