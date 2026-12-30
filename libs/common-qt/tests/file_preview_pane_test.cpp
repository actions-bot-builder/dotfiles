#include <common-qt/feedback_button.h>
#include <common-qt/file_preview_audio_provider.h>
#include <common-qt/file_preview_pane.h>
#include <common-qt/lazy_file_tree_widget.h>
#include <common-qt/theme.h>

#include <QImageReader>
#include <QProcess>
#include <QSlider>
#include <QStandardPaths>
#include <QtTest>
#include <common-qt/widgets.h>

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
#include <KSyntaxHighlighting/SyntaxHighlighter>
#endif

class FilePreviewPaneTest : public QObject {
  Q_OBJECT

private slots:
  void showsAndCopiesATextFile();
  void copyRefusesFilesLargerThanThePreviewLimit();
  void showsTextDirectly();
  void showsFolderPlaceholder();
  void showsFolderContentsAsATree();
  void showsAnImage();
  void showsAVideo();
  void showsAudioWithWaveform();
  void audioPreviewCanBeAbsent();
  void showsAlbumArtBesideTheWaveform();
  void longAudioUsesSeekSlider();
  void showsShortSizesForFolderEntries();
  void sortsDirectoryEntriesByNameAndSize();
  void showsTransportStreamSharedExtensionAsVideo();
  void showsTypeScriptSharedExtensionAsText_data();
  void showsTypeScriptSharedExtensionAsText();
  void svgPreviewBackgroundContrastsWithItsInk();
  void clearReturnsToThePlaceholder();
  void opensFullTextOnAnA4PageAndClosesWithSpace();
  void innerWidgetsShowThePanelSurface();
  void contentsDrawNoSecondBorder();
  void showsLineNumbersInLeftGutter();
  void hidesLineNumbersWhenDisabled();
  void ctrlCCopiesSelectedText();
};

namespace {

QString writeTextFile(const QTemporaryDir &dir) {
  const QString path = dir.filePath(QStringLiteral("note.txt"));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return {};
  }
  file.write(QByteArray("hello preview"));
  return path;
}

/// A PCM WAV whose header claims `dataBytes` of 8 kHz mono samples; only a
/// short body is written, so the file stays cheap to create.
QString writeWav(const QTemporaryDir &dir, qint64 dataBytes) {
  const QString path = dir.filePath(QStringLiteral("tone.wav"));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return {};
  }
  QByteArray header(44, '\0');
  const auto put32 = [&header](int offset, quint32 value) {
    header[offset] = static_cast<char>(value & 0xff);
    header[offset + 1] = static_cast<char>((value >> 8) & 0xff);
    header[offset + 2] = static_cast<char>((value >> 16) & 0xff);
    header[offset + 3] = static_cast<char>((value >> 24) & 0xff);
  };
  const auto put16 = [&header](int offset, quint16 value) {
    header[offset] = static_cast<char>(value & 0xff);
    header[offset + 1] = static_cast<char>((value >> 8) & 0xff);
  };
  header.replace(0, 4, "RIFF");
  put32(4, static_cast<quint32>(36 + dataBytes));
  header.replace(8, 4, "WAVE");
  header.replace(12, 4, "fmt ");
  put32(16, 16);
  put16(20, 1);
  put16(22, 1);
  put32(24, 8000);
  put32(28, 16000);
  put16(32, 2);
  put16(34, 16);
  header.replace(36, 4, "data");
  put32(40, static_cast<quint32>(dataBytes));
  file.write(header);
  file.write(QByteArray(qMin<qint64>(dataBytes, 800), '\0'));
  return path;
}

} // namespace

void FilePreviewPaneTest::showsAndCopiesATextFile() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = writeTextFile(dir);
  QVERIFY(!path.isEmpty());

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);
  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);
  QCOMPARE(text->toPlainText(), QStringLiteral("hello preview"));

  QPushButton *copy = pane.copyButton();
  QVERIFY(copy);
  QVERIFY(copy->isVisible());
  auto *feedback = qobject_cast<CommonUi::FeedbackButton *>(copy);
  QVERIFY(feedback);
  feedback->setResetTimeoutMs(40);

  QApplication::clipboard()->clear();
  copy->click();
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("hello preview"));
  QVERIFY(feedback->isShowingFeedback());
  QTRY_VERIFY_WITH_TIMEOUT(!feedback->isShowingFeedback(), 1000);
}

void FilePreviewPaneTest::copyRefusesFilesLargerThanThePreviewLimit() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = writeTextFile(dir);
  QVERIFY(!path.isEmpty());

  CommonUi::FilePreviewPane pane;
  pane.setTextSampleLimit(4);
  pane.showFile(path);
  auto *feedback = qobject_cast<CommonUi::FeedbackButton *>(pane.copyButton());
  QVERIFY(feedback);

  QApplication::clipboard()->setText(QStringLiteral("keep this"));
  feedback->click();

  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("keep this"));
  QVERIFY(feedback->isShowingFeedback());
  QVERIFY(feedback->toolTip().contains(QStringLiteral("4 byte")));
}

void FilePreviewPaneTest::showsTextDirectly() {
  CommonUi::FilePreviewPane pane;
  pane.showText(QStringLiteral("plain text body"), QStringLiteral("Markdown"));

  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);
  QCOMPARE(text->toPlainText(), QStringLiteral("plain text body"));
  QVERIFY(pane.currentFilePath().isEmpty());
  QVERIFY(!pane.copyButton()->isHidden());

  QApplication::clipboard()->clear();
  pane.copyButton()->click();
  QCOMPARE(QApplication::clipboard()->text(),
           QStringLiteral("plain text body"));
}

void FilePreviewPaneTest::showsFolderPlaceholder() {
  CommonUi::FilePreviewPane pane;
  pane.showDirectory(QStringLiteral("/tmp/some folder"));

  auto *message = pane.findChild<QLabel *>(QStringLiteral("previewMessage"));
  QVERIFY(message);
  QVERIFY(message->text().contains(QStringLiteral("/tmp/some folder")));
  QVERIFY(pane.copyButton()->isHidden());
}

void FilePreviewPaneTest::showsFolderContentsAsATree() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString root = dir.path();
  QVERIFY(QDir(root).mkpath(QStringLiteral("subfolder")));

  const QString topFile = root + QStringLiteral("/visible.txt");
  QFile file(topFile);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("x");
  file.close();

  const QString nestedFile = root + QStringLiteral("/subfolder/nested.txt");
  QFile nested(nestedFile);
  QVERIFY(nested.open(QIODevice::WriteOnly));
  nested.write("x");
  nested.close();

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showDirectory(root);
  auto *tree = pane.directoryTree();
  QVERIFY(tree);
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(stack);
  QCOMPARE(stack->currentWidget(), static_cast<QWidget *>(tree));
  QCOMPARE(tree->rootPaths(), QStringList({QDir::cleanPath(root)}));
  QCOMPARE(tree->topLevelItemCount(), 1);
  QVERIFY(!tree->fileDeletionEnabled());
  QVERIFY(pane.copyButton()->isHidden());

  auto *rootItem = tree->topLevelItem(0);
  QVERIFY(rootItem->isExpanded());

  QTreeWidgetItem *folderItem = nullptr;
  QStringList childNames;
  for (int row = 0; row < rootItem->childCount(); ++row) {
    QTreeWidgetItem *child = rootItem->child(row);
    childNames.append(child->text(0));
    if (child->text(0) == QStringLiteral("subfolder")) {
      folderItem = child;
    }
  }
  QVERIFY(childNames.contains(QStringLiteral("subfolder")));
  QVERIFY(childNames.contains(QStringLiteral("visible.txt")));
  QVERIFY(childNames.indexOf(QStringLiteral("subfolder")) <
          childNames.indexOf(QStringLiteral("visible.txt")));
  QVERIFY(folderItem);
  QVERIFY(!folderItem->isExpanded());

  // A single left click on a folder row expands it.
  const QRect folderRect = tree->visualItemRect(folderItem);
  QVERIFY(folderRect.isValid());
  QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                    folderRect.center());
  QTRY_VERIFY(folderItem->isExpanded());
  QCOMPARE(folderItem->childCount(), 1);
  QCOMPARE(folderItem->child(0)->text(0), QStringLiteral("nested.txt"));
}

void FilePreviewPaneTest::showsAVideo() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString binDir = dir.filePath(QStringLiteral("bin"));
  QVERIFY(QDir().mkpath(binDir));
  const QString imagePath = dir.filePath(QStringLiteral("frame.png"));
  QImage fixture(10, 8, QImage::Format_RGB32);
  fixture.fill(Qt::green);
  QVERIFY(fixture.save(imagePath));

  const QString fakeFfmpegPath = binDir + QStringLiteral("/ffmpeg");
  QFile fakeFfmpeg(fakeFfmpegPath);
  QVERIFY(fakeFfmpeg.open(QIODevice::WriteOnly));
  fakeFfmpeg.write("#!/bin/sh\nexec cat \"$ASYNC_VIDEO_FRAME_FIXTURE\"\n");
  fakeFfmpeg.close();
  QVERIFY(fakeFfmpeg.setPermissions(
      QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner |
      QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther | QFile::ExeOther));

  const QByteArray oldPath = qgetenv("PATH");
  const QByteArray oldFixture = qgetenv("ASYNC_VIDEO_FRAME_FIXTURE");
  const bool hadFixture =
      qEnvironmentVariableIsSet("ASYNC_VIDEO_FRAME_FIXTURE");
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

  const QString videoPath = dir.filePath(QStringLiteral("sample.mp4"));
  QFile video(videoPath);
  QVERIFY(video.open(QIODevice::WriteOnly));
  video.write("dummy video data");
  video.close();

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(videoPath);
  QCOMPARE(pane.currentFilePath(), videoPath);
  QVERIFY(pane.copyButton()->isHidden());

  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  auto *scroll =
      pane.findChild<QWidget *>(QStringLiteral("previewImageScroll"));
  QVERIFY(stack);
  QVERIFY(scroll);
  QTRY_COMPARE_WITH_TIMEOUT(stack->currentWidget(), scroll, 5000);
  QVERIFY(!pane.copyButton()->isVisible());
}

// Audio plays in place: bare WAVs carry no cover, so the waveform stands alone.
void FilePreviewPaneTest::showsAudioWithWaveform() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = writeWav(dir, 8000);
  QVERIFY(!path.isEmpty());

  CommonUi::FilePreviewPane pane;
  pane.setAudioPreviewFactory(CommonUi::createFilePreviewAudioBinding);
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);

  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(stack);
  QCOMPARE(stack->currentWidget()->objectName(),
           QStringLiteral("previewAudioPanel"));
  QVERIFY(pane.copyButton()->isHidden());

  auto *waveform =
      pane.findChild<QWidget *>(QStringLiteral("previewAudioWaveform"));
  auto *slider =
      pane.findChild<QWidget *>(QStringLiteral("previewAudioSeekSlider"));
  auto *art = pane.findChild<QWidget *>(QStringLiteral("previewAudioArt"));
  QVERIFY(waveform);
  QVERIFY(slider);
  QVERIFY(art);
  QVERIFY(!waveform->isHidden());
  QVERIFY(slider->isHidden());
  QVERIFY(art->isHidden());
}

void FilePreviewPaneTest::audioPreviewCanBeAbsent() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = writeWav(dir, 8000);
  QVERIFY(!path.isEmpty());

  CommonUi::FilePreviewPane pane;
  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(stack);
  QCOMPARE(stack->currentWidget()->objectName(),
           QStringLiteral("previewMessage"));
  auto *message = qobject_cast<QLabel *>(stack->currentWidget());
  QVERIFY(message);
  QCOMPARE(message->text(),
           QStringLiteral("Audio preview is not enabled in this build."));
  QVERIFY(!pane.findChild<QWidget *>(QStringLiteral("previewAudioWaveform")));
}

// A file that carries a cover shows it beside the waveform instead of alone.
void FilePreviewPaneTest::showsAlbumArtBesideTheWaveform() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is not installed");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString wav = writeWav(dir, 16000);
  QVERIFY(!wav.isEmpty());

  QImage cover(64, 64, QImage::Format_RGB32);
  cover.fill(Qt::darkCyan);
  const QString coverPath = dir.filePath(QStringLiteral("cover.png"));
  QVERIFY(cover.save(coverPath));

  const QString path = dir.filePath(QStringLiteral("tagged.mp3"));
  QProcess ffmpeg;
  ffmpeg.start(QStringLiteral("ffmpeg"),
               {QStringLiteral("-y"),
                QStringLiteral("-hide_banner"),
                QStringLiteral("-loglevel"),
                QStringLiteral("error"),
                QStringLiteral("-i"),
                wav,
                QStringLiteral("-i"),
                coverPath,
                QStringLiteral("-map"),
                QStringLiteral("0:a"),
                QStringLiteral("-map"),
                QStringLiteral("1:v"),
                QStringLiteral("-c:a"),
                QStringLiteral("libmp3lame"),
                QStringLiteral("-c:v"),
                QStringLiteral("png"),
                QStringLiteral("-id3v2_version"),
                QStringLiteral("3"),
                QStringLiteral("-metadata:s:v"),
                QStringLiteral("title=Album cover"),
                QStringLiteral("-metadata:s:v"),
                QStringLiteral("comment=Cover (front)"),
                path});
  if (!ffmpeg.waitForFinished(15000) ||
      ffmpeg.exitStatus() != QProcess::NormalExit || ffmpeg.exitCode() != 0 ||
      !QFileInfo::exists(path)) {
    QSKIP("ffmpeg cannot tag an mp3 here");
  }

  CommonUi::FilePreviewPane pane;
  pane.setAudioPreviewFactory(CommonUi::createFilePreviewAudioBinding);
  pane.resize(420, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);

  auto *waveform =
      pane.findChild<QWidget *>(QStringLiteral("previewAudioWaveform"));
  auto *art = qobject_cast<QLabel *>(
      pane.findChild<QWidget *>(QStringLiteral("previewAudioArt")));
  QVERIFY(waveform);
  QVERIFY(art);
  QVERIFY(!waveform->isHidden());
  QVERIFY(!art->isHidden());
  QVERIFY(!art->pixmap().isNull());
}

// Past twenty minutes the decode behind a waveform costs more than it shows, so
// the panel falls back to a plain seek slider that still seeks the same file.
void FilePreviewPaneTest::longAudioUsesSeekSlider() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = writeWav(dir, 8000);
  QVERIFY(!path.isEmpty());

  CommonUi::FilePreviewPane pane;
  pane.setAudioPreviewFactory(CommonUi::createFilePreviewAudioBinding);
  pane.resize(400, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showAudio(path, 2 * 60 * 60 * 1000);

  auto *waveform =
      pane.findChild<QWidget *>(QStringLiteral("previewAudioWaveform"));
  auto *slider = qobject_cast<QSlider *>(
      pane.findChild<QWidget *>(QStringLiteral("previewAudioSeekSlider")));
  QVERIFY(waveform);
  QVERIFY(slider);
  QVERIFY(waveform->isHidden());
  QVERIFY(!slider->isHidden());
  QCOMPARE(slider->maximum(), 2 * 60 * 60);
}

// A folder preview shows sizes in short notation, and a folder opened later
// gets its own totals once it has rows to show them on.
void FilePreviewPaneTest::showsShortSizesForFolderEntries() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("sub")));

  QFile file(dir.filePath(QStringLiteral("visible.txt")));
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("abc");
  file.close();

  QFile nested(dir.filePath(QStringLiteral("sub/b.bin")));
  QVERIFY(nested.open(QIODevice::WriteOnly));
  nested.write(QByteArray(1024, '\0'));
  nested.close();

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));
  pane.showDirectory(dir.path());

  auto *tree = pane.directoryTree();
  QVERIFY(tree);
  QVERIFY(tree->sizesVisible());
  auto *rootItem = tree->topLevelItem(0);
  QVERIFY(rootItem);

  const auto childNamed = [rootItem](const QString &name) {
    for (int row = 0; row < rootItem->childCount(); ++row) {
      if (rootItem->child(row)->text(0) == name) {
        return rootItem->child(row);
      }
    }
    return static_cast<QTreeWidgetItem *>(nullptr);
  };

  QTreeWidgetItem *fileItem = childNamed(QStringLiteral("visible.txt"));
  QTreeWidgetItem *folderItem = childNamed(QStringLiteral("sub"));
  QVERIFY(fileItem);
  QVERIFY(folderItem);
  QCOMPARE(fileItem->text(1), QStringLiteral("3 B"));
  QTRY_COMPARE_WITH_TIMEOUT(folderItem->text(1), QStringLiteral("1.0 KiB"),
                            5000);
  QTRY_COMPARE_WITH_TIMEOUT(rootItem->text(1), QStringLiteral("1.0 KiB"), 5000);

  folderItem->setExpanded(true);
  QTRY_VERIFY_WITH_TIMEOUT(folderItem->childCount() == 1, 5000);
  QCOMPARE(folderItem->child(0)->text(1), QStringLiteral("1.0 KiB"));
}

void FilePreviewPaneTest::sortsDirectoryEntriesByNameAndSize() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("alpha")));
  QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("zeta")));

  const auto writeBytes = [](const QString &path, int size) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
      return false;
    }
    return file.write(QByteArray(size, 'x')) == size;
  };
  QVERIFY(writeBytes(dir.filePath(QStringLiteral("alpha/big.bin")), 2048));
  QVERIFY(writeBytes(dir.filePath(QStringLiteral("zeta/tiny.bin")), 10));
  QVERIFY(writeBytes(dir.filePath(QStringLiteral("beta.txt")), 100));
  QVERIFY(writeBytes(dir.filePath(QStringLiteral("gamma.txt")), 5000));

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));
  pane.showDirectory(dir.path());

  auto *tree = pane.directoryTree();
  QVERIFY(tree);
  auto *header = tree->header();
  QVERIFY(header);
  QVERIFY(header->sectionsClickable());
  QVERIFY(header->isSortIndicatorShown());

  auto *rootItem = tree->topLevelItem(0);
  QVERIFY(rootItem);
  const auto childNames = [rootItem]() {
    QStringList names;
    for (int row = 0; row < rootItem->childCount(); ++row) {
      names.append(rootItem->child(row)->text(0));
    }
    return names;
  };
  const auto sizeOf = [rootItem](const QString &name) {
    for (int row = 0; row < rootItem->childCount(); ++row) {
      if (rootItem->child(row)->text(0) == name) {
        return rootItem->child(row)->text(1);
      }
    }
    return QString();
  };
  const auto clickSection = [header](int section) {
    const int x = header->sectionViewportPosition(section) + header->sectionSize(section) / 2;
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(x, header->height() / 2));
    QApplication::processEvents();
  };

  QCOMPARE(header->sortIndicatorSection(), 0);
  QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
  QCOMPARE(childNames(), (QStringList{QStringLiteral("alpha"), QStringLiteral("zeta"),
                                      QStringLiteral("beta.txt"), QStringLiteral("gamma.txt")}));

  QTRY_COMPARE_WITH_TIMEOUT(sizeOf(QStringLiteral("alpha")), QStringLiteral("2.0 KiB"), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(sizeOf(QStringLiteral("zeta")), QStringLiteral("10 B"), 5000);

  clickSection(0);
  QCOMPARE(header->sortIndicatorSection(), 0);
  QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
  QCOMPARE(childNames(), (QStringList{QStringLiteral("zeta"), QStringLiteral("alpha"),
                                      QStringLiteral("gamma.txt"), QStringLiteral("beta.txt")}));

  clickSection(1);
  QCOMPARE(header->sortIndicatorSection(), 1);
  QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
  QCOMPARE(childNames(), (QStringList{QStringLiteral("gamma.txt"), QStringLiteral("alpha"),
                                      QStringLiteral("beta.txt"), QStringLiteral("zeta")}));

  clickSection(1);
  QCOMPARE(header->sortIndicatorSection(), 1);
  QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
  QCOMPARE(childNames(), (QStringList{QStringLiteral("zeta"), QStringLiteral("beta.txt"),
                                      QStringLiteral("alpha"), QStringLiteral("gamma.txt")}));

  clickSection(0);
  QCOMPARE(header->sortIndicatorSection(), 0);
  QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
  QCOMPARE(childNames(), (QStringList{QStringLiteral("alpha"), QStringLiteral("zeta"),
                                      QStringLiteral("beta.txt"), QStringLiteral("gamma.txt")}));
}

// `.ts`/`.mts` are TypeScript extensions as well as MPEG transport stream
// extensions. Text bytes must take the text path and keep the file-name
// language; an empty file is source too, even though it has no bytes to sniff.
void FilePreviewPaneTest::showsTypeScriptSharedExtensionAsText_data() {
  QTest::addColumn<QString>("suffix");
  QTest::addColumn<QByteArray>("source");

  const QByteArray source =
      "interface Point { x: number; }\nconst origin: Point = { x: 0 };\n";
  QTest::newRow("ts") << QStringLiteral("ts") << source;
  QTest::newRow("mts") << QStringLiteral("mts") << source;
  QTest::newRow("empty ts") << QStringLiteral("ts") << QByteArray();
}

void FilePreviewPaneTest::showsTypeScriptSharedExtensionAsText() {
  QFETCH(QString, suffix);
  QFETCH(QByteArray, source);

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("component.%1").arg(suffix));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(source);
  file.close();

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);

  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(text);
  QVERIFY(stack);
  QCOMPARE(stack->currentWidget(), static_cast<QWidget *>(text));
  QCOMPARE(text->toPlainText(), QString::fromUtf8(source));
  QVERIFY(pane.copyButton()->isVisible());

#ifdef HAVE_KF6_SYNTAX_HIGHLIGHTING
  auto *highlighter =
      text->document()->findChild<KSyntaxHighlighting::SyntaxHighlighter *>();
  QVERIFY(highlighter);
  QCOMPARE(highlighter->definition().name(), QStringLiteral("TypeScript"));
#endif
}

// The same .ts bytes decide the other way for a real MPEG transport stream: it
// must still reach the video path instead of showing a binary text preview.
void FilePreviewPaneTest::showsTransportStreamSharedExtensionAsVideo() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  QByteArray transportStream(188 * 5, '\0');
  for (int packet = 0; packet < 5; ++packet) {
    transportStream[packet * 188] = '\x47';
  }
  const QString path = dir.filePath(QStringLiteral("clip.ts"));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(transportStream);
  file.close();

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showFile(path);
  QCOMPARE(pane.currentFilePath(), path);

  auto *message = pane.findChild<QLabel *>(QStringLiteral("previewMessage"));
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(message);
  QVERIFY(stack);
  QCOMPARE(stack->currentWidget(), static_cast<QWidget *>(message));
  QCOMPARE(message->text(), QStringLiteral("Loading video preview…"));
  QVERIFY(pane.copyButton()->isHidden());
}

void FilePreviewPaneTest::showsAnImage() {
  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  QImage image(80, 40, QImage::Format_ARGB32);
  image.fill(Qt::red);
  pane.showImage(QPixmap::fromImage(image));

  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  auto *scroll =
      pane.findChild<QWidget *>(QStringLiteral("previewImageScroll"));
  QVERIFY(stack);
  QVERIFY(scroll);
  QCOMPARE(stack->currentWidget(), scroll);
  QVERIFY(!pane.copyButton()->isVisible());
}

void FilePreviewPaneTest::svgPreviewBackgroundContrastsWithItsInk() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const auto writeSvg = [&dir](const QString &name,
                               const QByteArray &pathData) {
    const QString path = dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
      return QString();
    }
    file.write(QByteArray("<svg xmlns=\"http://www.w3.org/2000/svg\" "
                          "width=\"32\" height=\"32\" "
                          "viewBox=\"0 0 32 32\">") +
               pathData + QByteArray("</svg>"));
    return path;
  };

  const QString whiteSvg =
      writeSvg(QStringLiteral("white.svg"),
               QByteArray("<path fill=\"#ffffff\" d=\"M4 4h24v24H4z\"/>"));
  const QString darkSvg =
      writeSvg(QStringLiteral("dark.svg"),
               QByteArray("<path fill=\"#000000\" d=\"M4 4h24v24H4z\"/>"));
  QVERIFY(!whiteSvg.isEmpty());
  QVERIFY(!darkSvg.isEmpty());
  if (!QImageReader(whiteSvg).canRead() || !QImageReader(darkSvg).canRead()) {
    QSKIP("SVG image plugin is not installed");
  }

  CommonUi::FilePreviewPane pane;
  pane.resize(400, 300);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  auto *label = pane.findChild<QLabel *>(QStringLiteral("previewImage"));
  QVERIFY(label);

  pane.showFile(whiteSvg);
  QTRY_VERIFY_WITH_TIMEOUT(!label->pixmap().isNull(), 2000);
  // White ink reads on the pane's own surface, so the label paints no canvas.
  QVERIFY(!label->autoFillBackground());

  pane.showFile(darkSvg);
  QTRY_VERIFY_WITH_TIMEOUT(label->autoFillBackground(), 2000);
  QCOMPARE(label->palette().color(QPalette::Window), QColor(Qt::white));

  QApplication::processEvents();
  const QPixmap shot = pane.grab();
  const qreal dpr = shot.devicePixelRatio();
  const QPoint sample = label->mapTo(&pane, QPoint(2, 2));
  const QColor pixel = shot.toImage().pixelColor(
      QPoint(qRound(sample.x() * dpr), qRound(sample.y() * dpr)));
  QCOMPARE(pixel, QColor(Qt::white));
}

void FilePreviewPaneTest::clearReturnsToThePlaceholder() {
  CommonUi::FilePreviewPane pane;
  pane.setPlaceholderText(QStringLiteral("Nothing selected"));
  pane.showText(QStringLiteral("body"));
  pane.clear();

  auto *message = pane.findChild<QLabel *>(QStringLiteral("previewMessage"));
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(message);
  QVERIFY(stack);
  QCOMPARE(message->text(), QStringLiteral("Nothing selected"));
  QCOMPARE(stack->currentWidget(), message);
  QVERIFY(pane.currentFilePath().isEmpty());
}

void FilePreviewPaneTest::opensFullTextOnAnA4PageAndClosesWithSpace() {
  CommonUi::FilePreviewPane pane;
  pane.showText(QStringLiteral("short preview"));

  const QString fullText =
      QStringLiteral("first line\nsecond line with spaces\nthird line");
  pane.openFullscreen(fullText);

  QPointer<QDialog> dialog;
  QTRY_VERIFY_WITH_TIMEOUT(
      (dialog = [&]() -> QDialog * {
        for (QWidget *widget : QApplication::topLevelWidgets()) {
          auto *candidate = qobject_cast<QDialog *>(widget);
          if (candidate && candidate->isVisible() &&
              candidate->findChild<QPlainTextEdit *>(
                  QStringLiteral("fullscreenText"))) {
            return candidate;
          }
        }
        return nullptr;
      }()),
      1000);

  auto *text =
      dialog->findChild<QPlainTextEdit *>(QStringLiteral("fullscreenText"));
  QVERIFY(text);
  QCOMPARE(text->toPlainText(), fullText);

  auto *page =
      dialog->findChild<QWidget *>(QStringLiteral("fullscreenTextPage"));
  QVERIFY(page);
  const QScreen *screen = QGuiApplication::screenAt(QCursor::pos());
  if (!screen) {
    screen = QGuiApplication::primaryScreen();
  }
  QVERIFY(screen);
  const QSize screenSize = screen->availableGeometry().size();
  QVERIFY(screenSize.height() - page->height() >= 100);
  QVERIFY(std::abs(page->height() / static_cast<double>(page->width()) -
                   1.414213562) < 0.01);

  QTest::keyClick(text, Qt::Key_Space);
  QTRY_VERIFY(!dialog || !dialog->isVisible());
}

// The pane is a @surface panel, but a plain child QWidget inherits the window
// background from the shared stylesheet. The header and the stack must not:
// their labels are transparent, so a #1c212b child shows through around them.
void FilePreviewPaneTest::innerWidgetsShowThePanelSurface() {
  CommonUi::applyTheme(qApp);

  CommonUi::FilePreviewPane pane;
  pane.resize(420, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));
  pane.clear();
  QApplication::processEvents();

  auto *header = pane.findChild<QWidget *>(QStringLiteral("previewHeader"));
  auto *stack =
      pane.findChild<QStackedWidget *>(QStringLiteral("previewStack"));
  QVERIFY(header);
  QVERIFY(stack);
  QVERIFY(header->height() > 0);

  const QPixmap shot = pane.grab();
  const QImage image = shot.toImage();
  const qreal dpr = shot.devicePixelRatio();
  const auto colorAt = [&image, dpr](const QPoint &point) {
    return image.pixelColor(
        QPoint(qRound(point.x() * dpr), qRound(point.y() * dpr)));
  };

  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);
  const QPoint headerPoint =
      header->mapTo(&pane, QPoint(4, header->height() / 2));
  QCOMPARE(colorAt(headerPoint), surface);

  const QPoint placeholderPoint =
      stack->mapTo(&pane, QPoint(stack->width() - 4, stack->height() / 2));
  QCOMPARE(colorAt(placeholderPoint), surface);
}

// The pane and its text view use inset shading without contrasting outlines.
void FilePreviewPaneTest::contentsDrawNoSecondBorder() {
  CommonUi::applyTheme(qApp);

  CommonUi::FilePreviewPane pane;
  pane.resize(420, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  const QColor border = CommonUi::themeColor(CommonUi::ColorRole::Border);

  // True when neither the top nor the bottom edge of `inner` draws the old
  // contrasting border colour. The text view has its own shallow inset shade.
  const auto hasNoBorderEdgeLine = [&pane, border](QWidget *inner) {
    if (!inner->isVisible() || inner->size().isEmpty()) {
      return false;
    }
    const QPixmap shot = pane.grab();
    const QImage image = shot.toImage();
    const qreal dpr = shot.devicePixelRatio();
    const auto colorAt = [&image, dpr](const QPoint &point) {
      return image.pixelColor(
          QPoint(qRound(point.x() * dpr), qRound(point.y() * dpr)));
    };
    const QRect rect(inner->mapTo(&pane, QPoint(0, 0)), inner->size());
    for (int x = rect.left() + 8; x < rect.right() - 8; x += 13) {
      if (colorAt(QPoint(x, rect.top())) == border) {
        return false;
      }
      if (colorAt(QPoint(x, rect.bottom())) == border) {
        return false;
      }
    }
    return true;
  };

  const QPixmap paneShot = pane.grab();
  QVERIFY(paneShot.toImage().pixelColor(QPoint(paneShot.width() / 2, 0)) !=
          border);

  pane.showText(QStringLiteral("plain text body"));
  QApplication::processEvents();
  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);
  QVERIFY(hasNoBorderEdgeLine(text));

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("subfolder")));
  QVERIFY(!writeTextFile(dir).isEmpty());

  pane.showDirectory(dir.path());
  QApplication::processEvents();
  auto *tree = pane.directoryTree();
  QVERIFY(tree);
  QVERIFY(tree->isVisible());
  tree->clearSelection();
  QApplication::processEvents();
  QVERIFY(hasNoBorderEdgeLine(tree));
}

void FilePreviewPaneTest::showsLineNumbersInLeftGutter() {
  CommonUi::FilePreviewPane pane;
  pane.resize(420, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showText(QStringLiteral("line 1\nline 2\nline 3"));
  QApplication::processEvents();

  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);
  auto *gutter = text->findChild<QWidget *>(QStringLiteral("lineNumberArea"));
  QVERIFY(gutter);
  QVERIFY(gutter->isVisible());
  QVERIFY(gutter->width() > 0);
  QCOMPARE(gutter->y(), text->viewport()->y());
  QCOMPARE(gutter->x() + gutter->width(), text->viewport()->x());
}

// A host that wants a plain document view (everything-search's preview) turns
// the gutter off; no text must reserve the left margin then.
void FilePreviewPaneTest::hidesLineNumbersWhenDisabled() {
  CommonUi::FilePreviewPane pane;
  pane.setLineNumbersVisible(false);
  QVERIFY(!pane.lineNumbersVisible());
  pane.resize(420, 320);
  pane.show();
  QVERIFY(QTest::qWaitForWindowExposed(&pane));

  pane.showText(QStringLiteral("line 1\nline 2\nline 3"));
  QApplication::processEvents();

  auto *text = pane.findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);
  auto *gutter = text->findChild<QWidget *>(QStringLiteral("lineNumberArea"));
  QVERIFY(gutter);
  QVERIFY(!gutter->isVisible());
  QCOMPARE(gutter->width(), 0);

  pane.setLineNumbersVisible(true);
  QVERIFY(pane.lineNumbersVisible());
  QApplication::processEvents();
  QVERIFY(gutter->isVisible());
  QVERIFY(gutter->width() > 0);
}

void FilePreviewPaneTest::ctrlCCopiesSelectedText() {
  QWidget window;
  auto *layout = new QVBoxLayout(&window);
  auto *pane = new CommonUi::FilePreviewPane(&window);
  layout->addWidget(pane);

  int windowCopyCount = 0;
  auto *shortcut = new QShortcut(QKeySequence::Copy, &window);
  shortcut->setContext(Qt::WindowShortcut);
  QObject::connect(shortcut, &QShortcut::activated, &window,
                   [&windowCopyCount]() { ++windowCopyCount; });

  window.resize(400, 300);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  pane->showText(QStringLiteral("first line\nsecond line"));
  auto *text = pane->findChild<QPlainTextEdit *>(QStringLiteral("previewText"));
  QVERIFY(text);

  text->setFocus();
  QApplication::processEvents();
  QTRY_VERIFY(text->hasFocus());

  QApplication::clipboard()->clear();
  QTest::keyClick(text, Qt::Key_C, Qt::ControlModifier);
  QApplication::processEvents();
  QCOMPARE(windowCopyCount, 1);
  QVERIFY(QApplication::clipboard()->text().isEmpty());

  QTextCursor cursor = text->textCursor();
  cursor.setPosition(0);
  cursor.setPosition(5, QTextCursor::KeepAnchor);
  text->setTextCursor(cursor);
  QCOMPARE(text->textCursor().selectedText(), QStringLiteral("first"));

  QTest::keyClick(text, Qt::Key_C, Qt::ControlModifier);
  QApplication::processEvents();

  QCOMPARE(windowCopyCount, 1);
  QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("first"));
}

QTEST_MAIN(FilePreviewPaneTest)
#include "file_preview_pane_test.moc"
