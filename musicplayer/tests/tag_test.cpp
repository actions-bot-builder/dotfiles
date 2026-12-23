#include "metadata/tag_reader.h"
#include "models/library_scan.h"
#include "ui/artist_alias_dialog.h"
#include "ui/tageditor_dialog.h"
#include <common-qt/file_mtime_guard.h>
#include <common-qt/inline_completer.h>
#include <common-qt/proxy_style.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>
#include <QDir>
#include <QComboBox>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QPushButton>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

namespace {

QByteArray mp3Frames() {
  QByteArray frames;
  for (int frame = 0; frame < 4; ++frame) {
    frames += QByteArray::fromHex("fffb90c0") + QByteArray(413, '\0');
  }
  return frames;
}

} // namespace

class TagTest : public QObject {
  Q_OBJECT

private slots:
  void testFormatDuration();
  void testReadMissingFileFallsBack();
  void testAlbumArtWriteAndRemove();
  void testAlbumArtWriteLeavesOpenReaderUntouched();
  void testAlbumArtUndoAndRedo();
  void testPreservesModificationTime();
  void testTagEditorPreservesModificationTime();
  void testTagEditorSuggestsSimilarArtistAfterInference_data();
  void testTagEditorSuggestsSimilarArtistAfterInference();
  void testTagEditorSuggestsSimilarArtistForTypo();
  void testTagEditorShowsCaseInsensitiveArtistCompletion();
  void testTagEditorCompletesArtistsAfterSemicolon();
  void testArtistAliasDialogFiltersSelectsAndRemovesAlias();
  void testLibraryScanIncludesHiddenFoldersAndDeduplicatesOverlap();
  void testSetFileDateKeepsTimeOfDay();
};

void TagTest::testFormatDuration() {
  const struct {
    qint64 ms;
    const char *expected;
  } cases[] = {{0, "0:00"}, {5000, "0:05"}, {65000, "1:05"}, {3600000, "60:00"}};
  for (const auto &c : cases) {
    QCOMPARE(TrackItem::formatDuration(c.ms), QString::fromUtf8(c.expected));
  }
}

void TagTest::testReadMissingFileFallsBack() {
  TrackItem item;
  const bool ok = TagReader::readMetadata("/non/existent/audio_track.mp3", item);
  QVERIFY(!ok);
  QCOMPARE(item.title, QStringLiteral("audio_track"));
}

void TagTest::testAlbumArtWriteAndRemove() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("track.mp3"));
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(mp3Frames()) > 0);
  }

  QImage art(40, 40, QImage::Format_RGB32);
  art.fill(Qt::blue);
  const QString imagePath = temp.filePath(QStringLiteral("art.jpg"));
  QVERIFY(art.save(imagePath, "JPEG"));

  QVERIFY(TagReader::extractAlbumArtData(songPath).isEmpty());
  QVERIFY(TagReader::writeAlbumArt(songPath, imagePath));

  const QByteArray embedded = TagReader::extractAlbumArtData(songPath);
  QVERIFY(!embedded.isEmpty());

  QVERIFY(TagReader::removeAlbumArt(songPath));
  QVERIFY(TagReader::extractAlbumArtData(songPath).isEmpty());
}

void TagTest::testAlbumArtWriteLeavesOpenReaderUntouched() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("playing.mp3"));
  const QByteArray audio = mp3Frames();
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(audio) == audio.size());
  }

  // A player keeps the audio file open for the whole track. Growing the tag
  // must not shift the bytes underneath that handle, or playback position
  // drifts from the audio and runs to the end early.
  QFile playing(songPath);
  QVERIFY(playing.open(QIODevice::ReadOnly));
  QCOMPARE(playing.readAll(), audio);

  QImage art(400, 400, QImage::Format_RGB32);
  for (int y = 0; y < art.height(); ++y) {
    for (int x = 0; x < art.width(); ++x) {
      art.setPixel(x, y, qRgb((x * 7) % 256, (y * 11) % 256, (x * y) % 256));
    }
  }
  const QString imagePath = temp.filePath(QStringLiteral("covered.jpg"));
  QVERIFY(art.save(imagePath, "JPEG"));
  QVERIFY(TagReader::writeAlbumArt(songPath, imagePath));

  QVERIFY(playing.seek(0));
  QCOMPARE(playing.readAll(), audio);
  QVERIFY(!TagReader::extractAlbumArtData(songPath).isEmpty());

  QVERIFY(TagReader::writeMetadata(songPath, QStringLiteral("Title"), QStringLiteral("Artist"),
                                   QStringLiteral("Album"), QStringLiteral("Rock"), 2024, 2));
  QVERIFY(playing.seek(0));
  QCOMPARE(playing.readAll(), audio);
  TrackItem updated;
  QVERIFY(TagReader::readMetadata(songPath, updated));
  QCOMPARE(updated.title, QStringLiteral("Title"));
}

void TagTest::testAlbumArtUndoAndRedo() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("undo_track.mp3"));
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(mp3Frames()) > 0);
  }

  QImage art(40, 40, QImage::Format_RGB32);
  art.fill(Qt::green);
  const QString imagePath = temp.filePath(QStringLiteral("cover.jpg"));
  QVERIFY(art.save(imagePath, "JPEG"));
  QFile imgFile(imagePath);
  QVERIFY(imgFile.open(QIODevice::ReadOnly));
  const QByteArray artBytes = imgFile.readAll();
  QVERIFY(!artBytes.isEmpty());

  QUndoStack undoStack;
  QString notifiedPath;
  auto callback = [&notifiedPath](const QString &path) { notifiedPath = path; };

  // 1. Adding art on a bare file
  AlbumArtChange addChange;
  addChange.filePath = songPath;
  const CommonUi::EmbeddedPicture front = CommonUi::EmbeddedPicture::frontCover(
      artBytes, QStringLiteral("image/jpeg"), QStringLiteral("Front"));
  CommonUi::EmbeddedPicture back = front;
  back.type = CommonUi::EmbeddedPicture::kTypeBackCover;
  back.description = QStringLiteral("Back");
  addChange.newPictures = {front, back};

  undoStack.push(
      TagReader::albumArtCommand({addChange}, QStringLiteral("Set album art"), callback));
  QCOMPARE(undoStack.undoText(), QStringLiteral("Set album art"));
  QCOMPARE(notifiedPath, songPath);
  QCOMPARE(TagReader::extractAlbumArtData(songPath), artBytes);
  QCOMPARE(TagReader::extractPictures(songPath), addChange.newPictures);

  // Undo adding art: art removed
  notifiedPath.clear();
  undoStack.undo();
  QCOMPARE(notifiedPath, songPath);
  QVERIFY(TagReader::extractAlbumArtData(songPath).isEmpty());

  // Redo adding art: art restored
  notifiedPath.clear();
  undoStack.redo();
  QCOMPARE(notifiedPath, songPath);
  QCOMPARE(TagReader::extractAlbumArtData(songPath), artBytes);
  QCOMPARE(TagReader::extractPictures(songPath), addChange.newPictures);

  // 2. Removing art
  AlbumArtChange remChange;
  remChange.filePath = songPath;
  remChange.oldPictures = addChange.newPictures;

  undoStack.push(
      TagReader::albumArtCommand({remChange}, QStringLiteral("Remove album art"), callback));
  QCOMPARE(undoStack.undoText(), QStringLiteral("Remove album art"));
  QVERIFY(TagReader::extractAlbumArtData(songPath).isEmpty());

  // Undo removing art: original art restored
  notifiedPath.clear();
  undoStack.undo();
  QCOMPARE(notifiedPath, songPath);
  QCOMPARE(TagReader::extractAlbumArtData(songPath), artBytes);
  QCOMPARE(TagReader::extractPictures(songPath), addChange.newPictures);

  // Redo removing art: art removed again
  notifiedPath.clear();
  undoStack.redo();
  QCOMPARE(notifiedPath, songPath);
  QVERIFY(TagReader::extractAlbumArtData(songPath).isEmpty());
  QVERIFY(TagReader::extractPictures(songPath).isEmpty());
}

void TagTest::testPreservesModificationTime() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("mtime_test.mp3"));
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(mp3Frames()) > 0);
  }

  auto currentMtime = [&songPath]() {
    QFileInfo fi(songPath);
    fi.refresh();
    return fi.lastModified().toMSecsSinceEpoch();
  };

  const qint64 initialMtime = currentMtime();
  const qint64 originalEpochMs = initialMtime - 3600000LL;
  const QDateTime originalDate = QDateTime::fromMSecsSinceEpoch(originalEpochMs);
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(songPath, originalDate));

  const qint64 recordedMtime = currentMtime();
  QVERIFY(recordedMtime != initialMtime);
  QVERIFY(qAbs(recordedMtime - originalEpochMs) <= 1000);

  // 1. Tag editing preserves mtime
  QVERIFY(TagReader::writeMetadata(songPath, QStringLiteral("Title"), QStringLiteral("Artist"),
                                   QStringLiteral("Album"), QStringLiteral("Rock"), 2020, 1));
  QVERIFY(qAbs(currentMtime() - recordedMtime) <= 1000);

  // 2. Setting album art preserves mtime
  QImage art(20, 20, QImage::Format_RGB32);
  art.fill(Qt::red);
  const QString imagePath = temp.filePath(QStringLiteral("art.jpg"));
  QVERIFY(art.save(imagePath, "JPEG"));

  QVERIFY(TagReader::writeAlbumArt(songPath, imagePath));
  QVERIFY(qAbs(currentMtime() - recordedMtime) <= 1000);

  // 3. Removing album art preserves mtime
  QVERIFY(TagReader::removeAlbumArt(songPath));
  QVERIFY(qAbs(currentMtime() - recordedMtime) <= 1000);
}

void TagTest::testTagEditorPreservesModificationTime() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("editor_mtime.mp3"));
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray audio = mp3Frames();
    QCOMPARE(file.write(audio), audio.size());
  }

  const QDateTime oldMtime = QDateTime::fromSecsSinceEpoch(946684800);
  QVERIFY(TagReader::setFileMtime(songPath, oldMtime));
  QFileInfo info(songPath);
  info.refresh();
  const qint64 originalMtime = info.lastModified().toMSecsSinceEpoch();

  TrackItem item;
  item.filePath = songPath;
  item.title = QStringLiteral("Before");
  TagEditorDialog dialog(item);
  const QList<QLineEdit *> edits = dialog.findChildren<QLineEdit *>();
  QVERIFY(!edits.isEmpty());
  edits.first()->setText(QStringLiteral("After"));

  QVERIFY(QMetaObject::invokeMethod(&dialog, "onSaveClicked", Qt::DirectConnection));
  QCOMPARE(dialog.result(), static_cast<int>(QDialog::Accepted));

  info.refresh();
  QCOMPARE(info.lastModified().toMSecsSinceEpoch(), originalMtime);

  TrackItem updated;
  QVERIFY(TagReader::readMetadata(songPath, updated));
  QCOMPARE(updated.title, QStringLiteral("After"));
}

void TagTest::testTagEditorSuggestsSimilarArtistAfterInference_data() {
  QTest::addColumn<QString>("filePath");
  QTest::addColumn<QStringList>("knownArtists");
  QTest::addColumn<QString>("expectedArtist");
  QTest::addColumn<QString>("expectedHint");
  QTest::addColumn<bool>("hintVisible");

  QTest::newRow("typo single artist") << QStringLiteral("/music/THE BEATELS - Yellow Submarine.mp3")
      << QStringList{QStringLiteral("The Beatles"), QStringLiteral("The Beach Boys")}
      << QStringLiteral("THE BEATELS") << QStringLiteral("Similar to: The Beatles") << true;

  QTest::newRow("exact match") << QStringLiteral("/music/the beatles - Yellow Submarine.mp3")
      << QStringList{QStringLiteral("The Beatles")} << QStringLiteral("the beatles") << QString() << false;

  QTest::newRow("multiple artists with spaces around ampersand")
      << QStringLiteral("/music/duzy & beansclub - luv u seek (final edit).mp3")
      << QStringList{QStringLiteral("duzy"), QStringLiteral("beansclub")}
      << QStringLiteral("duzy;beansclub") << QString() << false;

  QTest::newRow("multiple artists without spaces")
      << QStringLiteral("/music/duzy&beansclub - luv u seek.mp3")
      << QStringList{QStringLiteral("duzy"), QStringLiteral("beansclub")}
      << QStringLiteral("duzy;beansclub") << QString() << false;

  QTest::newRow("multiple artists with space before ampersand")
      << QStringLiteral("/music/duzy &beansclub - luv u seek.mp3")
      << QStringList{QStringLiteral("duzy"), QStringLiteral("beansclub")}
      << QStringLiteral("duzy;beansclub") << QString() << false;

  QTest::newRow("multiple artists with space after ampersand")
      << QStringLiteral("/music/duzy& beansclub - luv u seek.mp3")
      << QStringList{QStringLiteral("duzy"), QStringLiteral("beansclub")}
      << QStringLiteral("duzy;beansclub") << QString() << false;

  QTest::newRow("full-width comma with trailing space")
      << QStringLiteral("/music/duzy， beansclub - luv u seek (0.65x).mp3")
      << QStringList{QStringLiteral("duzy"), QStringLiteral("beansclub")}
      << QStringLiteral("duzy;beansclub") << QString() << false;

  QTest::newRow("standalone ft")
      << QStringLiteral("/music/Alex ft Megan McDuffee- Hologram Lover.mp3")
      << QStringList{QStringLiteral("Alex"), QStringLiteral("Megan McDuffee")}
      << QStringLiteral("Alex;Megan McDuffee") << QString() << false;

  QTest::newRow("standalone ft is case-insensitive")
      << QStringLiteral("/music/Alex FT Megan McDuffee - Hologram Lover.mp3")
      << QStringList{QStringLiteral("Alex"), QStringLiteral("Megan McDuffee")}
      << QStringLiteral("Alex;Megan McDuffee") << QString() << false;

  QTest::newRow("ft inside a word is part of the name")
      << QStringLiteral("/music/Daft Punk - One More Time.mp3")
      << QStringList{QStringLiteral("Daft Punk")}
      << QStringLiteral("Daft Punk") << QString() << false;

  QTest::newRow("three artists")
      << QStringLiteral("/music/artist one & artist two & artist three - title.mp3")
      << QStringList{QStringLiteral("artist one"), QStringLiteral("artist two"), QStringLiteral("artist three")}
      << QStringLiteral("artist one;artist two;artist three") << QString() << false;
}

void TagTest::testTagEditorSuggestsSimilarArtistAfterInference() {
  QFETCH(QString, filePath);
  QFETCH(QStringList, knownArtists);
  QFETCH(QString, expectedArtist);
  QFETCH(QString, expectedHint);
  QFETCH(bool, hintVisible);

  CommonUi::installProxyStyle(qApp);
  TrackItem item;
  item.filePath = filePath;
  TagEditorDialog dialog(item, knownArtists);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  QVERIFY(QMetaObject::invokeMethod(&dialog, "onInferFromPathClicked", Qt::DirectConnection));

  auto *artistEdit = dialog.findChild<QLineEdit *>(QStringLiteral("artistTagEdit"));
  auto *similarHint = dialog.findChild<QLabel *>(QStringLiteral("similarArtistHint"));
  QVERIFY(artistEdit);
  QVERIFY(similarHint);
  QCOMPARE(artistEdit->text(), expectedArtist);

  if (hintVisible) {
    QCOMPARE(similarHint->text(), expectedHint);
    QVERIFY(!similarHint->isHidden());
    QCOMPARE(similarHint->palette().color(QPalette::WindowText),
             CommonUi::themeColor(CommonUi::ColorRole::Orange));
  } else {
    QVERIFY(similarHint->isHidden());
  }
}

void TagTest::testTagEditorSuggestsSimilarArtistForTypo() {
  CommonUi::installProxyStyle(qApp);
  TrackItem item;
  item.filePath = QStringLiteral("/music/song.mp3");
  item.artist = QStringLiteral("initial");
  TagEditorDialog dialog(item, {QStringLiteral("Favright"), QStringLiteral("The Beatles")});
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *artistEdit = dialog.findChild<QLineEdit *>(QStringLiteral("artistTagEdit"));
  auto *similarHint = dialog.findChild<QLabel *>(QStringLiteral("similarArtistHint"));
  QVERIFY(artistEdit);
  QVERIFY(similarHint);

  artistEdit->setText(QStringLiteral("Favroght"));
  QCOMPARE(similarHint->text(), QStringLiteral("Similar to: Favright"));
  QVERIFY(!similarHint->isHidden());
  QCOMPARE(similarHint->palette().color(QPalette::WindowText),
           CommonUi::themeColor(CommonUi::ColorRole::Orange));

  // Correcting it to the existing artist hides the hint
  artistEdit->setText(QStringLiteral("Favright"));
  QVERIFY(similarHint->isHidden());
}

void TagTest::testTagEditorShowsCaseInsensitiveArtistCompletion() {
  CommonUi::installProxyStyle(qApp);
  TrackItem item;
  item.artist = QStringLiteral("initial");
  TagEditorDialog dialog(item, {QStringLiteral("The Beatles"), QStringLiteral("The Beach Boys")});
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *artistEdit = dialog.findChild<QLineEdit *>(QStringLiteral("artistTagEdit"));
  auto *completer =
      dialog.findChild<CommonUi::InlineCompleter *>(QStringLiteral("artistTagCompleter"));
  QVERIFY(artistEdit);
  QVERIFY(completer);

  artistEdit->setText(QStringLiteral("tHe Bea"));
  QCOMPARE(completer->completionSuffix(), QStringLiteral("tles"));
  artistEdit->setFocus();
  QApplication::processEvents();

  const QImage shot = artistEdit->grab().toImage();
  const QColor dim = CommonUi::themeColor(CommonUi::ColorRole::DimText);
  bool hasDimPixel = false;
  for (int y = 0; y < shot.height() && !hasDimPixel; ++y) {
    for (int x = 0; x < shot.width(); ++x) {
      const QColor c = shot.pixelColor(x, y);
      if (qAbs(c.red() - dim.red()) <= 10 && qAbs(c.green() - dim.green()) <= 10 &&
          qAbs(c.blue() - dim.blue()) <= 10) {
        hasDimPixel = true;
        break;
      }
    }
  }
  QVERIFY(hasDimPixel);

  // On Tab, it fills in the suggestion
  QTest::keyClick(artistEdit, Qt::Key_Tab);
  QCOMPARE(artistEdit->text(), QStringLiteral("The Beatles"));
  QVERIFY(completer->completionSuffix().isEmpty());

  artistEdit->setText(QStringLiteral("tHe Bea"));
  QCOMPARE(completer->completionSuffix(), QStringLiteral("tles"));
  artistEdit->setCursorPosition(3);
  QVERIFY(completer->completionSuffix().isEmpty());
  artistEdit->setText(QStringLiteral("The Beatles"));
  QVERIFY(completer->completionSuffix().isEmpty());
}

void TagTest::testTagEditorCompletesArtistsAfterSemicolon() {
  CommonUi::installProxyStyle(qApp);
  TrackItem item;
  item.artist = QStringLiteral("initial");
  TagEditorDialog dialog(item, {QStringLiteral("The Beatles"), QStringLiteral("The Beach Boys")});
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *artistEdit = dialog.findChild<QLineEdit *>(QStringLiteral("artistTagEdit"));
  auto *completer =
      dialog.findChild<CommonUi::InlineCompleter *>(QStringLiteral("artistTagCompleter"));
  QVERIFY(artistEdit);
  QVERIFY(completer);
  artistEdit->setFocus();

  // Only the name after the last separator is completed; the earlier names
  // stay as typed.
  artistEdit->setText(QStringLiteral("The Beatles; the bea"));
  QCOMPARE(completer->completionSuffix(), QStringLiteral("tles"));
  QCOMPARE(completer->suggestion(), QStringLiteral("The Beatles; The Beatles"));
  QTest::keyClick(artistEdit, Qt::Key_Tab);
  QCOMPARE(artistEdit->text(), QStringLiteral("The Beatles; The Beatles"));

  // The whitespace after the semicolon is kept in the filled text.
  artistEdit->setText(QStringLiteral("The Beach Boys;  tHe Bea"));
  QCOMPARE(completer->completionSuffix(), QStringLiteral("tles"));
  QCOMPARE(completer->suggestion(), QStringLiteral("The Beach Boys;  The Beatles"));

  artistEdit->setText(QStringLiteral("The Beatles; "));
  QVERIFY(!completer->hasSuggestion());
}

void TagTest::testArtistAliasDialogFiltersSelectsAndRemovesAlias() {
  CommonUi::installProxyStyle(qApp);
  TrackItem item;
  TagEditorDialog tagDialog(item, {QStringLiteral("Example Artist")});
  QVERIFY(!tagDialog.findChild<QComboBox *>(QStringLiteral("artistAliasCombo")));
  QVERIFY(!tagDialog.findChild<QLineEdit *>(QStringLiteral("artistAliasEdit")));

  ArtistAliasDialog dialog(
      QStringLiteral("Примерный Артист"),
      {QStringLiteral("Примерный Артист"), QStringLiteral("Example Artist"),
       QStringLiteral("Jose Garcia"), QStringLiteral("Hidden Folder Artist")},
      QStringLiteral("Example Artist"));
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *list = dialog.findChild<QListWidget *>(QStringLiteral("aliasArtistList"));
  auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("aliasArtistFilter"));
  QVERIFY(list);
  QVERIFY(filter);
  QCOMPARE(list->count(), 3);
  QCOMPARE(dialog.selectedAliasArtist(), QStringLiteral("Example Artist"));
  QVERIFY(list->findItems(QStringLiteral("Примерный Артист"), Qt::MatchExactly).isEmpty());
  QVERIFY(!list->findItems(QStringLiteral("Hidden Folder Artist"), Qt::MatchExactly).isEmpty());

  filter->setText(QStringLiteral("hidden"));
  int visibleCount = 0;
  bool hiddenVisible = false;
  for (int index = 0; index < list->count(); ++index) {
    const QListWidgetItem *listItem = list->item(index);
    if (listItem->isHidden()) {
      continue;
    }
    ++visibleCount;
    if (listItem->text() == QStringLiteral("Hidden Folder Artist")) {
      hiddenVisible = true;
    }
  }
  QCOMPARE(visibleCount, 1);
  QVERIFY(hiddenVisible);
  QCOMPARE(dialog.selectedAliasArtist(), QString());

  const QList<QListWidgetItem *> matches =
      list->findItems(QStringLiteral("Hidden Folder Artist"), Qt::MatchExactly);
  QVERIFY(!matches.isEmpty());
  list->setCurrentItem(matches.first());
  QCOMPARE(dialog.selectedAliasArtist(), QStringLiteral("Hidden Folder Artist"));
  QVERIFY(!dialog.removeAliasRequested());

  auto *saveButton = dialog.findChild<QPushButton *>(QStringLiteral("saveArtistAliasButton"));
  QVERIFY(saveButton);
  saveButton->click();
  QCOMPARE(dialog.result(), static_cast<int>(QDialog::Accepted));
  QCOMPARE(dialog.selectedAliasArtist(), QStringLiteral("Hidden Folder Artist"));

  ArtistAliasDialog removable(QStringLiteral("Примерный Артист"),
                              {QStringLiteral("Example Artist")},
                              QStringLiteral("Example Artist"));
  removable.show();
  QVERIFY(QTest::qWaitForWindowExposed(&removable));
  auto *removeButton =
      removable.findChild<QPushButton *>(QStringLiteral("removeArtistAliasButton"));
  QVERIFY(removeButton);
  removeButton->click();
  QVERIFY(removable.removeAliasRequested());
  QCOMPARE(removable.result(), static_cast<int>(QDialog::Accepted));
}

void TagTest::testLibraryScanIncludesHiddenFoldersAndDeduplicatesOverlap() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString musicFolder = temp.filePath(QStringLiteral("music"));
  const QString nestedHiddenFolder = musicFolder + QStringLiteral("/hidden");
  const QString ignoredFolder = musicFolder + QStringLiteral("/ignored");
  const QString similarName = musicFolder + QStringLiteral("/ignored-neighbor");
  const QString externalHiddenFolder = temp.filePath(QStringLiteral("hidden-outside-music"));
  QVERIFY(QDir().mkpath(nestedHiddenFolder));
  QVERIFY(QDir().mkpath(ignoredFolder));
  QVERIFY(QDir().mkpath(similarName));
  QVERIFY(QDir().mkpath(externalHiddenFolder));

  const auto writeTaggedTrack = [](const QString &path, const QString &artist) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(mp3Frames()) <= 0) {
      return false;
    }
    file.close();
    return TagReader::writeMetadata(path, QFileInfo(path).completeBaseName(), artist,
                                    QString(), QString(), 0, 0);
  };
  QVERIFY(writeTaggedTrack(musicFolder + QStringLiteral("/music.mp3"),
                           QStringLiteral("Music Artist")));
  QVERIFY(writeTaggedTrack(nestedHiddenFolder + QStringLiteral("/nested.mp3"),
                           QStringLiteral("Nested Hidden Artist")));
  QVERIFY(writeTaggedTrack(ignoredFolder + QStringLiteral("/ignored.mp3"),
                           QStringLiteral("Ignored Artist")));
  QVERIFY(writeTaggedTrack(similarName + QStringLiteral("/neighbor.mp3"),
                           QStringLiteral("Neighbor Artist")));
  QVERIFY(writeTaggedTrack(externalHiddenFolder + QStringLiteral("/outside.mp3"),
                           QStringLiteral("External Hidden Artist")));

  const QList<TrackItem> tracks =
      scanAudioFolders({musicFolder, nestedHiddenFolder, externalHiddenFolder}, {ignoredFolder});
  QCOMPARE(tracks.size(), 4);

  QSet<QString> artists;
  for (const TrackItem &track : tracks) {
    artists.insert(track.artist);
  }
  QVERIFY(artists.contains(QStringLiteral("Music Artist")));
  QVERIFY(artists.contains(QStringLiteral("Nested Hidden Artist")));
  QVERIFY(artists.contains(QStringLiteral("External Hidden Artist")));
  QVERIFY(!artists.contains(QStringLiteral("Ignored Artist")));
  QVERIFY(artists.contains(QStringLiteral("Neighbor Artist")));

  QCOMPARE(scanAudioFolders({musicFolder}, {QStringLiteral("/")}).size(), 0);
}

void TagTest::testSetFileDateKeepsTimeOfDay() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString songPath = temp.filePath(QStringLiteral("date_test.mp3"));
  {
    QFile file(songPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(mp3Frames()) > 0);
  }

  const QDateTime original(QDate(2020, 5, 4), QTime(14, 37, 12));
  QVERIFY(TagReader::setFileMtime(songPath, original));

  QVERIFY(TagReader::setFileDate(songPath, QDate(2021, 8, 9)));
  QFileInfo fi(songPath);
  fi.refresh();
  QCOMPARE(fi.lastModified().date(), QDate(2021, 8, 9));
  // Only the date moves; the time of day is left where it was.
  QCOMPARE(fi.lastModified().time().hour(), 14);
  QCOMPARE(fi.lastModified().time().minute(), 37);

  QVERIFY(!TagReader::setFileDate(temp.filePath(QStringLiteral("missing.mp3")), QDate(2021, 8, 9)));
  QVERIFY(!TagReader::setFileDate(songPath, QDate()));
}

QTEST_MAIN(TagTest)
#include "tag_test.moc"
