#include "library/kindlecontroller.h"
#include "library/kindleimportdialog.h"
#include "library/kindlelibrary.h"

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

namespace {

QString readFixture(const QString &relativePath) {
  const QString path = QFINDTESTDATA(relativePath);
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QString::fromUtf8(file.readAll());
}

/// A stand-in for the ssh binary: records its arguments, prints `stdoutText`
/// (and `stderrText` on the error channel), then exits with `exitCode`.
QString writeFakeSsh(QTemporaryDir &dir, const QString &name, const QString &stdoutText,
                     const QString &stderrText = QString(), int exitCode = 0) {
  const QString path = dir.path() + QLatin1Char('/') + name;
  QFile script(path);
  if (!script.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return {};
  }
  QString body =
      QStringLiteral("#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$(dirname \"$0\")/%1.args\"\n")
          .arg(name);
  if (!stderrText.isEmpty()) {
    body += QStringLiteral("cat >&2 <<'KINDLE_ERR'\n%1\nKINDLE_ERR\n").arg(stderrText);
  }
  body += QStringLiteral("cat <<'KINDLE_DUMP'\n%1\nKINDLE_DUMP\n").arg(stdoutText);
  body += QStringLiteral("exit %1\n").arg(exitCode);
  script.write(body.toUtf8());
  script.close();
  script.setPermissions(script.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
  return path;
}

QString deviceDump() {
  const QString epub = readFixture(QStringLiteral("fixtures/koreader_metadata.epub.lua"));
  const QString mobi = readFixture(QStringLiteral("fixtures/koreader_metadata_finished.mobi.lua"));
  return QStringLiteral("@@BOOKS\n"
                        "./Example Book.epub\n"
                        "./Finished Book.mobi\n"
                        "./Unopened.pdf\n"
                        "./cover.png\n"
                        "@@END\n"
                        "./Example Book.sdr/metadata.epub.lua\n%1\n"
                        "./Finished Book.sdr/metadata.mobi.lua\n%2\n")
      .arg(epub, mobi);
}

const KindleBook *findBook(const QList<KindleBook> &books, const QString &fileName) {
  for (const KindleBook &book : books) {
    if (book.fileName == fileName) {
      return &book;
    }
  }
  return nullptr;
}

} // namespace

class KindleTest : public QObject {
  Q_OBJECT

private slots:
  void locatesTheSidecarBesideTheBook();
  void recognisesBookFileNames();
  void titlesKepubBooksWithoutTheFormatSuffix();
  void keepsIdsStableAndInsideTheApiAlphabet();
  void readsKoreaderProgress();
  void treatsFinishedBooksAsComplete();
  void ignoresASidecarOfAnotherDocument();
  void acceptsASidecarThatDiffersOnlyInCase();
  void parsesTheDeviceDump();
  void readsTheDeviceThroughSsh();
  void reportsAnUnreachableDevice();
  void dialogListsTheBooksAndItsRetrySurvivesAFailedRead();
  void dialogImportsOnlyTheCheckedBooks();
  void dialogKeepsIgnoredBooksOutOfEveryLaterImport();
  void dialogKeepsTheSelectionWhileFilteringAndIgnoring();
  void importedBookBecomesAProgressedBookItem();
  void controllerMergesImportedBookWithExistingState();
  void openLibraryMatchPicksOnlyAPlausibleBook();
  void normalizesOpenLibrarySearchText_data();
  void normalizesOpenLibrarySearchText();
  void openLibraryQueryUsesTitleAndAuthorOnly_data();
  void openLibraryQueryUsesTitleAndAuthorOnly();
};

void KindleTest::locatesTheSidecarBesideTheBook() {
  QCOMPARE(KindleLibrary::sidecarPathFor(QStringLiteral("/mnt/us/documents/Example Novel C.epub")),
           QStringLiteral("/mnt/us/documents/Example Novel C.sdr/metadata.epub.lua"));
  QCOMPARE(KindleLibrary::sidecarPathFor(QStringLiteral("/mnt/us/documents/Example Novel C.mobi")),
           QStringLiteral("/mnt/us/documents/Example Novel C.sdr/metadata.mobi.lua"));
  // KOReader strips only the last extension, so a kepub keeps its ".kepub".
  QCOMPARE(KindleLibrary::sidecarPathFor(QStringLiteral("/docs/Book.kepub.epub")),
           QStringLiteral("/docs/Book.kepub.sdr/metadata.epub.lua"));
  QCOMPARE(KindleLibrary::sidecarPathFor(QStringLiteral("/docs/noextension")), QString());
}

void KindleTest::recognisesBookFileNames() {
  QVERIFY(KindleLibrary::isBookFileName(QStringLiteral("Example Novel C.epub")));
  QVERIFY(KindleLibrary::isBookFileName(QStringLiteral("Example Novel C.EPUB")));
  QVERIFY(KindleLibrary::isBookFileName(QStringLiteral("Book.kepub.epub")));
  QVERIFY(KindleLibrary::isBookFileName(QStringLiteral("Scan.azw3")));
  QVERIFY(KindleLibrary::isBookFileName(QStringLiteral("Paper.pdf")));
  QVERIFY(!KindleLibrary::isBookFileName(QStringLiteral("Example Novel C.sdr")));
  QVERIFY(!KindleLibrary::isBookFileName(QStringLiteral("metadata.epub.lua")));
  QVERIFY(!KindleLibrary::isBookFileName(QStringLiteral("Example Novel C.apnx")));
  QVERIFY(!KindleLibrary::isBookFileName(QStringLiteral("cover.png")));
}

void KindleTest::titlesKepubBooksWithoutTheFormatSuffix() {
  const QList<KindleBook> books =
      KindleLibrary::booksFromDump(QByteArrayLiteral("@@BOOKS\n./Example Novel C.kepub.epub\n@@END\n"),
                                   QStringLiteral("/mnt/us/documents"));
  QCOMPARE(books.size(), 1);
  QCOMPARE(books.first().fileName, QStringLiteral("Example Novel C.kepub.epub"));
  QCOMPARE(books.first().title, QStringLiteral("Example Novel C"));
  // The id is derived from the file name, so existing imports stay the same item.
  QCOMPARE(books.first().id, KindleLibrary::bookIdFor(QStringLiteral("Example Novel C.kepub.epub")));
}

void KindleTest::keepsIdsStableAndInsideTheApiAlphabet() {
  const QRegularExpression alphabet(QStringLiteral("^[a-z0-9:_-]+$"));
  const QString id = KindleLibrary::bookIdFor(QStringLiteral("Example Novel C - Example Author A.epub"));
  QVERIFY2(alphabet.match(id).hasMatch(), qPrintable(id));
  QVERIFY(id.startsWith(QStringLiteral("kindle:")));
  QVERIFY(id.contains(QStringLiteral("example-novel-c-example-author-a")));
  // Stable for the same file, so a re-import updates the same item.
  QCOMPARE(KindleLibrary::bookIdFor(QStringLiteral("Example Novel C - Example Author A.epub")), id);
  // A different file always gets a different id, including two names that slug
  // the same, and the same name in another format.
  QVERIFY(KindleLibrary::bookIdFor(QStringLiteral("Example Novel C: Example Author A.epub")) != id);
  QVERIFY(KindleLibrary::bookIdFor(QStringLiteral("Example Novel C - Example Author A.mobi")) != id);
  // Unusual names never leak characters the API rejects.
  const QString odd = KindleLibrary::bookIdFor(QStringLiteral("¿Qué? — 100% *wild* name!.pdf"));
  QVERIFY2(alphabet.match(odd).hasMatch(), qPrintable(odd));
}

void KindleTest::readsKoreaderProgress() {
  KindleBook book;
  book.fileName = QStringLiteral("Example Book.epub");
  QVERIFY(KindleLibrary::parseKoreaderMetadata(
      readFixture(QStringLiteral("fixtures/koreader_metadata.epub.lua")), &book));
  QCOMPARE(book.title, QStringLiteral("Example Book"));
  QCOMPARE(book.creator, QStringLiteral("Example Author"));
  QCOMPARE(book.series, QStringLiteral("Example Series"));
  QCOMPARE(book.pages, 400u);
  QCOMPARE(book.percent, 0.42);
  QCOMPARE(book.progress, 168u);
  QVERIFY(book.hasProgress);
  QVERIFY(!book.finished);
  QCOMPARE(book.lastRead, QStringLiteral("2026-07-21"));
}

void KindleTest::treatsFinishedBooksAsComplete() {
  KindleBook book;
  book.fileName = QStringLiteral("Finished Book.mobi");
  QVERIFY(KindleLibrary::parseKoreaderMetadata(
      readFixture(QStringLiteral("fixtures/koreader_metadata_finished.mobi.lua")), &book));
  // The mobi has no embedded metadata: the title falls back to the stats entry
  // and "N/A" authors mean no author rather than an author called N/A.
  QCOMPARE(book.title, QStringLiteral("Finished Book - Some Author"));
  QCOMPARE(book.creator, QString());
  QCOMPARE(book.series, QString());
  QCOMPARE(book.pages, 250u);
  QVERIFY(book.finished);
  QCOMPARE(book.progress, 250u);

  // "complete" without a percentage still counts as finished.
  KindleBook statusOnly;
  statusOnly.fileName = QStringLiteral("Done.epub");
  QVERIFY(KindleLibrary::parseKoreaderMetadata(
      QStringLiteral("return {\n"
                     "    [\"doc_pages\"] = 10,\n"
                     "    [\"doc_path\"] = \"/mnt/us/documents/Done.epub\",\n"
                     "    [\"summary\"] = {\n"
                     "        [\"status\"] = \"complete\",\n"
                     "    },\n"
                     "}\n"),
      &statusOnly));
  QVERIFY(statusOnly.finished);
  QCOMPARE(statusOnly.percent, 1.0);
  QCOMPARE(statusOnly.progress, 10u);

  // A sidecar that is not KOReader's metadata is rejected instead of half-read.
  KindleBook junk;
  QVERIFY(!KindleLibrary::parseKoreaderMetadata(QStringLiteral("not lua at all"), &junk));
}

void KindleTest::ignoresASidecarOfAnotherDocument() {
  KindleBook book;
  book.fileName = QStringLiteral("Different Book.epub");
  QVERIFY(!KindleLibrary::parseKoreaderMetadata(
      readFixture(QStringLiteral("fixtures/koreader_metadata.epub.lua")), &book));
  QVERIFY(!book.hasProgress);
  QCOMPARE(book.pages, 0u);
}

/// A rename on a case-insensitive filesystem leaves the sidecar pointing at the
/// old spelling; the progress still belongs to this book.
void KindleTest::acceptsASidecarThatDiffersOnlyInCase() {
  KindleBook book;
  book.fileName = QStringLiteral("example book.epub");
  QVERIFY(KindleLibrary::parseKoreaderMetadata(
      readFixture(QStringLiteral("fixtures/koreader_metadata.epub.lua")), &book));
  QCOMPARE(book.title, QStringLiteral("Example Book"));
  QCOMPARE(book.pages, 400u);
  QVERIFY(book.hasProgress);
  QCOMPARE(book.progress, 168u);
}

void KindleTest::parsesTheDeviceDump() {
  const QList<KindleBook> books =
      KindleLibrary::booksFromDump(deviceDump().toUtf8(), QStringLiteral("/mnt/us/documents"));
  QCOMPARE(books.size(), 3);

  const KindleBook *example = findBook(books, QStringLiteral("Example Book.epub"));
  QVERIFY(example);
  QCOMPARE(example->devicePath, QStringLiteral("/mnt/us/documents/Example Book.epub"));
  QCOMPARE(example->title, QStringLiteral("Example Book"));
  QCOMPARE(example->progress, 168u);
  QVERIFY(example->hasProgress);

  const KindleBook *finished = findBook(books, QStringLiteral("Finished Book.mobi"));
  QVERIFY(finished);
  QVERIFY(finished->finished);
  QCOMPARE(finished->progress, 250u);

  // A book KOReader never opened is still imported, just without progress.
  const KindleBook *unopened = findBook(books, QStringLiteral("Unopened.pdf"));
  QVERIFY(unopened);
  QVERIFY(!unopened->hasProgress);
  QCOMPARE(unopened->pages, 0u);
  QCOMPARE(unopened->title, QStringLiteral("Unopened"));
  QCOMPARE(unopened->id, KindleLibrary::bookIdFor(QStringLiteral("Unopened.pdf")));

  // Non-book files on the card are not imported.
  QVERIFY(!findBook(books, QStringLiteral("cover.png")));
}

void KindleTest::readsTheDeviceThroughSsh() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-ok"), deviceDump());
  QVERIFY(!script.isEmpty());

  KindleLibrary library;
  library.setSshProgram(script);

  KindleLibrary::Connection connection;
  connection.host = QStringLiteral("kindle");
  connection.port = 2222;
  connection.user = QStringLiteral("root");
  connection.documentsDir = QStringLiteral("/mnt/us/documents");

  QList<KindleBook> books;
  QString error;
  bool finished = false;
  QEventLoop loop;
  library.fetch(connection, [&](bool ok, const QList<KindleBook> &result, const QString &message) {
    finished = true;
    if (ok) {
      books = result;
    } else {
      error = message;
    }
    loop.quit();
  });
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  loop.exec();
  QVERIFY2(finished, "the fetch never reported back");
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(books.size(), 3);

  // The device is addressed with the configured user, host, port and folder.
  QFile argsFile(dir.path() + QStringLiteral("/ssh-ok.args"));
  QVERIFY(argsFile.open(QIODevice::ReadOnly));
  const QString arguments = QString::fromUtf8(argsFile.readAll());
  QVERIFY(arguments.contains(QStringLiteral("-p\n2222\n")));
  QVERIFY(arguments.contains(QStringLiteral("root@kindle")));
  QVERIFY(arguments.contains(QStringLiteral("/mnt/us/documents")));
}

void KindleTest::reportsAnUnreachableDevice() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-fail"), QString(),
                                      QStringLiteral("ssh: connect to host kindle port 2222: "
                                                     "Connection refused"),
                                      255);
  QVERIFY(!script.isEmpty());

  KindleLibrary library;
  library.setSshProgram(script);

  bool okResult = true;
  QString error;
  QEventLoop loop;
  library.fetch(KindleLibrary::Connection(),
                [&](bool ok, const QList<KindleBook> &, const QString &message) {
                  okResult = ok;
                  error = message;
                  loop.quit();
                });
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  loop.exec();
  QVERIFY(!okResult);
  QVERIFY2(error.contains(QStringLiteral("Connection refused")), qPrintable(error));
}

void KindleTest::dialogListsTheBooksAndItsRetrySurvivesAFailedRead() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-fail"), QString(),
                                      QStringLiteral("ssh: connect to host kindle port 2222: "
                                                     "Connection refused"),
                                      255);
  KindleLibrary library;
  library.setSshProgram(script);

  KindleImportDialog dialog(KindleLibrary::Connection(), &library, {}, {}, {});
  QTRY_VERIFY(!dialog.isLoading());
  QCOMPARE(dialog.bookCount(), 0);
  auto *status = dialog.findChild<QLabel *>(QStringLiteral("kindleImportStatus"));
  auto *retry = dialog.findChild<QPushButton *>(QStringLiteral("kindleImportRetry"));
  auto *importButton = dialog.findChild<QPushButton *>(QStringLiteral("kindleImportSelected"));
  QVERIFY(status);
  QVERIFY(retry);
  QVERIFY(importButton);
  QVERIFY2(status->text().contains(QStringLiteral("Connection refused")),
           qPrintable(status->text()));
  QVERIFY(retry->isVisibleTo(&dialog));
  QVERIFY(!importButton->isEnabled());
}

void KindleTest::dialogImportsOnlyTheCheckedBooks() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-ok"), deviceDump());
  KindleLibrary library;
  library.setSshProgram(script);

  QSet<QString> existing;
  existing.insert(KindleLibrary::bookIdFor(QStringLiteral("Example Book.epub")));
  KindleImportDialog dialog(KindleLibrary::Connection(), &library, existing, {}, {});
  QTRY_COMPARE(dialog.bookCount(), 3);
  QCOMPARE(dialog.selectedCount(), 3);

  auto *list = dialog.findChild<QListWidget *>(QStringLiteral("kindleImportList"));
  auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("kindleImportFilter"));
  auto *importButton = dialog.findChild<QPushButton *>(QStringLiteral("kindleImportSelected"));
  QVERIFY(list);
  QVERIFY(filter);
  QVERIFY(importButton);
  QCOMPARE(list->count(), 3);
  QVERIFY(importButton->text().contains(QStringLiteral("3")));

  // The filter narrows what an import would take.
  filter->setText(QStringLiteral("finished"));
  QCOMPARE(dialog.selectedCount(), 1);
  QVERIFY(importButton->text().contains(QStringLiteral("1")));

  QSignalSpy spy(&dialog, &KindleImportDialog::importRequested);
  QVERIFY(spy.isValid());
  importButton->click();
  QCOMPARE(spy.count(), 1);
  const auto book = spy.at(0).at(0).value<KindleBook>();
  QCOMPARE(book.fileName, QStringLiteral("Finished Book.mobi"));
  QVERIFY(book.finished);
}

/// An ignored book stays out of every later import (the daemon persists it).
void KindleTest::dialogKeepsIgnoredBooksOutOfEveryLaterImport() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-ok"), deviceDump());
  KindleLibrary library;
  library.setSshProgram(script);

  const QString ignoredId = KindleLibrary::bookIdFor(QStringLiteral("Unopened.pdf"));

  QStringList imported;
  {
    KindleImportDialog dialog(KindleLibrary::Connection(), &library, {},
                              {ignoredId}, {});
    connect(&dialog, &KindleImportDialog::importRequested, this,
            [&imported](const KindleBook &book) { imported.append(book.fileName); });
    QTRY_COMPARE(dialog.bookCount(), 3);
    QCOMPARE(dialog.ignoredCount(), 1);
    // The ignored book is listed but never selected.
    QCOMPARE(dialog.selectedCount(), 2);
    auto *list = dialog.findChild<QListWidget *>(QStringLiteral("kindleImportList"));
    QVERIFY(list);
    QCOMPARE(list->count(), 3);
    bool sawIgnoredRow = false;
    for (int row = 0; row < list->count(); ++row) {
      if (list->item(row)->data(Qt::UserRole).toString() != ignoredId) {
        continue;
      }
      sawIgnoredRow = true;
      QVERIFY(!(list->item(row)->flags() & Qt::ItemIsUserCheckable));
      QVERIFY2(list->item(row)->text().contains(QStringLiteral("ignored")),
               qPrintable(list->item(row)->text()));
    }
    QVERIFY(sawIgnoredRow);

    // "Select all" means every book except the one already refused.
    dialog.findChild<QPushButton *>(QStringLiteral("kindleImportSelectAll"))->click();
    QCOMPARE(dialog.selectedCount(), 2);

    dialog.findChild<QPushButton *>(QStringLiteral("kindleImportSelected"))->click();
  }
  QCOMPARE(imported.size(), 2);
  QVERIFY(!imported.contains(QStringLiteral("Unopened.pdf")));

  // A fresh dialog is handed the same answer, which the daemon owns.
  {
    bool recorded = false;
    KindleImportDialog dialog(
        KindleLibrary::Connection(), &library, {}, {ignoredId},
        [&recorded](const QString &, bool ignored) { recorded = !ignored; });
    QTRY_COMPARE(dialog.bookCount(), 3);
    QCOMPARE(dialog.selectedCount(), 2);

    // Un-ignoring makes it importable again.
    dialog.setBookIgnored(ignoredId, false);
    QCOMPARE(dialog.selectedCount(), 3);
    QVERIFY(recorded);
  }
}

/// Rebuilding the list for a filter or an ignore toggle must not silently
/// re-check books the user unchecked.
void KindleTest::dialogKeepsTheSelectionWhileFilteringAndIgnoring() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString script = writeFakeSsh(dir, QStringLiteral("ssh-ok"), deviceDump());
  KindleLibrary library;
  library.setSshProgram(script);

  KindleImportDialog dialog(KindleLibrary::Connection(), &library, {}, {}, {});
  QTRY_COMPARE(dialog.bookCount(), 3);
  auto *list = dialog.findChild<QListWidget *>(QStringLiteral("kindleImportList"));
  auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("kindleImportFilter"));
  QVERIFY(list);
  QVERIFY(filter);
  QCOMPARE(dialog.selectedCount(), 3);

  const QString unopenedId = KindleLibrary::bookIdFor(QStringLiteral("Unopened.pdf"));
  for (int row = 0; row < list->count(); ++row) {
    if (list->item(row)->data(Qt::UserRole).toString() == unopenedId) {
      list->item(row)->setCheckState(Qt::Unchecked);
    }
  }
  QCOMPARE(dialog.selectedCount(), 2);

  // Filtering rebuilds the rows; the unchecked book stays unchecked.
  filter->setText(QStringLiteral("book"));
  QCOMPARE(dialog.selectedCount(), 2);
  filter->clear();
  QCOMPARE(dialog.selectedCount(), 2);

  // Ignoring another book leaves the rest of the selection alone.
  const QString exampleId = KindleLibrary::bookIdFor(QStringLiteral("Example Book.epub"));
  dialog.setBookIgnored(exampleId, true);
  QCOMPARE(dialog.selectedCount(), 1);

  // Un-ignoring offers it again, checked, while the user's earlier choice holds.
  dialog.setBookIgnored(exampleId, false);
  QCOMPARE(dialog.selectedCount(), 2);
  QVERIFY(!dialog.isBookIgnored(exampleId));
  for (int row = 0; row < list->count(); ++row) {
    const QListWidgetItem *item = list->item(row);
    if (item->data(Qt::UserRole).toString() == unopenedId) {
      QCOMPARE(item->checkState(), Qt::Unchecked);
    }
  }
}

void KindleTest::importedBookBecomesAProgressedBookItem() {
  const QList<KindleBook> books =
      KindleLibrary::booksFromDump(deviceDump().toUtf8(), QStringLiteral("/mnt/us/documents"));

  const KindleBook *example = findBook(books, QStringLiteral("Example Book.epub"));
  QVERIFY(example);
  const MediaItem item = KindleLibrary::toMediaItem(*example);
  QCOMPARE(item.id, example->id);
  QCOMPARE(item.type, QStringLiteral("book"));
  QVERIFY(item.isBook());
  QCOMPARE(item.title, QStringLiteral("Example Book"));
  QCOMPARE(item.creator, QStringLiteral("Example Author"));
  QCOMPARE(item.unitName, QStringLiteral("Page"));
  QCOMPARE(item.totalUnits.value_or(0), 400u);
  QCOMPARE(item.progress.value_or(0), 168u);
  QVERIFY(!item.completedAt.isValid());

  const KindleBook *finished = findBook(books, QStringLiteral("Finished Book.mobi"));
  QVERIFY(finished);
  const MediaItem done = KindleLibrary::toMediaItem(*finished);
  QCOMPARE(done.progress.value_or(0), done.totalUnits.value_or(0));
  QVERIFY(done.completedAt.isValid());
  QCOMPARE(done.completedAt.date(), QDate(2026, 6, 1));
  QVERIFY(done.isCompleted());
}

void KindleTest::controllerMergesImportedBookWithExistingState() {
  KindleBook book;
  book.fileName = QStringLiteral("Example Novel C.epub");
  book.id = KindleLibrary::bookIdFor(book.fileName);
  book.title = QStringLiteral("Example Novel C");
  book.creator = QStringLiteral("Example Author A");
  book.pages = 412;
  book.progress = 200;
  book.hasProgress = true;
  book.finished = true;
  book.lastRead = QStringLiteral("2020-01-05");

  MediaItem existing;
  existing.id = book.id;
  existing.type = QStringLiteral("book");
  existing.title = QStringLiteral("Old title");
  existing.creator = QStringLiteral("Old author");
  existing.notes = QStringLiteral("signed copy");
  existing.tags = QStringList{QStringLiteral("OWNED")};
  existing.isBacklog = true;
  existing.addedAt = QDateTime::fromString(QStringLiteral("2019-02-03T04:05:06Z"), Qt::ISODate);
  existing.coverUrl = QStringLiteral("https://covers.test/manual.jpg");
  existing.posterStatus = QStringLiteral("manual");
  existing.totalUnits = 100;
  existing.progress = 10;

  MediaItem merged = KindleController::mergedBookItem(book, &existing);
  QCOMPARE(merged.id, book.id);
  QCOMPARE(merged.title, book.title);
  QCOMPARE(merged.creator, book.creator);
  QCOMPARE(merged.totalUnits.value_or(0), 412u);
  QCOMPARE(merged.progress.value_or(0), 200u);
  QVERIFY(merged.completedAt.isValid());
  QCOMPARE(merged.completedAt.toLocalTime().date(), QDate(2020, 1, 5));
  QCOMPARE(merged.lastRead, book.lastRead);
  // Library-owned fields survive the re-import.
  QCOMPARE(merged.notes, existing.notes);
  QCOMPARE(merged.tags, existing.tags);
  QCOMPARE(merged.isBacklog, true);
  QCOMPARE(merged.addedAt, existing.addedAt);
  QCOMPARE(merged.coverUrl, existing.coverUrl);
  QCOMPARE(merged.posterStatus, existing.posterStatus);

  // A device that does not report state keeps the stored reading fields.
  KindleBook unopened;
  unopened.fileName = book.fileName;
  unopened.id = book.id;
  unopened.title = book.title;
  existing.completedAt = QDateTime::fromString(QStringLiteral("2018-06-07T00:00:00Z"),
                                               Qt::ISODate);
  MediaItem preserved = KindleController::mergedBookItem(unopened, &existing);
  QCOMPARE(preserved.creator, existing.creator);
  QCOMPARE(preserved.totalUnits.value_or(0), 100u);
  QCOMPARE(preserved.progress.value_or(0), 10u);
  QCOMPARE(preserved.completedAt, existing.completedAt);
  QCOMPARE(preserved.notes, existing.notes);
}

void KindleTest::openLibraryMatchPicksOnlyAPlausibleBook() {
  const auto result = [](const QString &title, const QString &author,
                         const QString &cover = QStringLiteral("https://covers.example/1.jpg")) {
    BookSearchResult book;
    book.id = QStringLiteral("ol:OL1W");
    book.title = title;
    book.author = author;
    book.coverUrl = cover;
    return book;
  };
  const auto book = [](const QString &title, const QString &creator) {
    KindleBook entry;
    entry.fileName = title + QStringLiteral(".epub");
    entry.title = title;
    entry.creator = creator;
    return entry;
  };

  // The first result that names the book wins.
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(
               book(QStringLiteral("Example Novel B"), QStringLiteral("Example Author D")),
               {result(QStringLiteral("Another Book"), QStringLiteral("Someone")),
                result(QStringLiteral("Example Novel B"), QStringLiteral("Example Author D"))}),
           1);

  // The device's file name form ("Title - Author" when KOReader never opened
  // the book) still matches the bare title.
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(
               book(QStringLiteral("Example Novel B - Example Author D"), QString()),
               {result(QStringLiteral("Example Novel B"), QStringLiteral("Example Author D"))}),
           0);

  // An author that contradicts the device's is not a match, so the import is
  // flagged for review instead of given the wrong cover.
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(
               book(QStringLiteral("Example Novel B"), QStringLiteral("Example Author D")),
               {result(QStringLiteral("Example Novel B"), QStringLiteral("Someone Else"))}),
           -1);

  // A single short shared word is not enough, and a result without cover art
  // cannot serve as the poster.
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(
               book(QStringLiteral("Example Novel C Part Two"), QString()),
               {result(QStringLiteral("Example"), QString()),
                result(QStringLiteral("Example Novel C Part Two"), QString(), QString())}),
           -1);
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(book(QStringLiteral("Example Novel C Part Two"), QString()),
                                               {result(QStringLiteral("Example Novel C Part Two"), QString())}),
           0);

  // Nothing on the page matches.
  QCOMPARE(KindleLibrary::bestOpenLibraryMatch(book(QStringLiteral("Example Novel C Part Two"), QString()), {}), -1);
}

void KindleTest::normalizesOpenLibrarySearchText_data() {
  QTest::addColumn<QString>("raw");
  QTest::addColumn<QString>("expected");

  // The file name of a series entry: the number is a device convention.
  QTest::newRow("series-number") << "1. Autumn - David Moody" << "autumn david moody";
  QTest::newRow("two-digit-series") << "12. The Hobbit.epub" << "the hobbit epub";
  // A year in the title is the title, so the prefix rule stops at three digits.
  QTest::newRow("year-title") << "1984 - George Orwell" << "1984 george orwell";
  QTest::newRow("year-title-with-dot") << "2001. A Space Odyssey" << "2001 a space odyssey";
  // Anna's Archive names carry the author after the title; the rest is file
  // management and must never be searched for.
  QTest::newRow("annas-archive")
      << QStringLiteral("Empire of the Vampire 3_ Empire of the Dawn -- Jay Kristoff -- 2025 -- "
                        "St. Martin's Publishing Group -- 5fd569309c36ddb9d48a7e05fa663e31 -- "
                        "Anna’s Archive")
      << QStringLiteral("empire of the vampire 3 empire of the dawn jay kristoff");
  // The same shape without the archive marker: the year starts the tail.
  QTest::newRow("year-tail") << "Example Novel C -- Example Author A -- 1965 -- Penguin"
                               << "example novel c example author a";
  // A segment carrying digits is edition data, not the author.
  QTest::newRow("edition-tail") << "Example Novel C -- 2nd Edition -- 2020 -- Penguin"
                                 << "example novel c 2nd edition";
  // Straight apostrophe, no year: the archive marker alone ends the name.
  QTest::newRow("archive-only")
      << "Example Novel C -- Example Author A -- 5fd569309c36ddb9d48a7e05fa663e31 -- Anna's Archive"
      << "example novel c example author a";
  // A name with no tail keeps both fields.
  QTest::newRow("no-tail") << "Example Novel C -- Example Author A"
                            << "example novel c example author a";
  // Three digits still number the series; four are a title ("1984").
  QTest::newRow("three-digit-series") << "123. Example Novel C" << "example novel c";
  QTest::newRow("leading-space-series") << "  1. Example Novel C" << "example novel c";
  QTest::newRow("four-digit-title") << "1984" << "1984";
  // Punctuation separates words; accented letters stay letters.
  QTest::newRow("punctuation") << "Sci-Fi: An Anthology (Volume 2!)"
                               << "sci fi an anthology volume 2";
  QTest::newRow("accents") << "Cien años de soledad" << "cien años de soledad";
  QTest::newRow("symbols") << "C++ Primer, 5th ed." << "c primer 5th ed";
  QTest::newRow("whitespace") << "  Example Novel C\t\nExample  Author A  "
                               << "example novel c example author a";
  QTest::newRow("empty") << "" << "";
}

void KindleTest::normalizesOpenLibrarySearchText() {
  QFETCH(QString, raw);
  QFETCH(QString, expected);
  QCOMPARE(KindleLibrary::normalizeSearchText(raw), expected);
}

void KindleTest::openLibraryQueryUsesTitleAndAuthorOnly_data() {
  QTest::addColumn<QString>("title");
  QTest::addColumn<QString>("creator");
  QTest::addColumn<QString>("fileName");
  QTest::addColumn<QString>("expected");

  QTest::newRow("clean") << "Example Novel C" << "Example Author A" << "Example Novel C.epub"
                          << "example novel c example author a";
  // The device name already carries the author: appending creator again would
  // make the catalogue match weaker, not stronger.
  QTest::newRow("author-in-title")
      << "1. Autumn - David Moody" << "David Moody" << "1. Autumn - David Moody.epub"
      << "autumn david moody";
  QTest::newRow("no-creator") << "1. Autumn - David Moody" << "" << "1. Autumn - David Moody.epub"
                              << "autumn david moody";
  // A book KOReader never opened has no title, only its file name.
  QTest::newRow("file-name-fallback")
      << "" << "" << "12. Example Novel D - Example Author B.epub"
      << "example novel d example author b";
  QTest::newRow("annas-archive")
      << QStringLiteral("Empire of the Vampire 3_ Empire of the Dawn -- Jay Kristoff -- 2025 -- "
                        "St. Martin's Publishing Group -- 5fd569309c36ddb9d48a7e05fa663e31 -- "
                        "Anna’s Archive")
      << "" << "book.epub"
      << "empire of the vampire 3 empire of the dawn jay kristoff";
  // The creator is only repeated when it adds information.
  QTest::newRow("creator-differs-in-punctuation")
      << "Example Novel C - E. Author" << "E Author" << "Example Novel C - E. Author.epub"
      << "example novel c e author";
  QTest::newRow("creator-only") << "" << "1. Example Author A" << "" << "example author a";
  QTest::newRow("nothing") << "" << "" << "" << "";
}

void KindleTest::openLibraryQueryUsesTitleAndAuthorOnly() {
  QFETCH(QString, title);
  QFETCH(QString, creator);
  QFETCH(QString, fileName);
  QFETCH(QString, expected);

  KindleBook book;
  book.title = title;
  book.creator = creator;
  book.fileName = fileName;
  QCOMPARE(KindleLibrary::openLibraryQuery(book), expected);
}

QTEST_MAIN(KindleTest)
#include "kindle_test.moc"
