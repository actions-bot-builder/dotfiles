#include "bookmarks/import/bookmarkimportcontroller.h"
#include "bookmarks/import/bookmarkimportdialog.h"
#include "bookmarks/view/bookmarkmodel.h"
#include "bookmarks/sync/bookmarkoperation.h"
#include "bookmarks/sync/bookmarkoutbox.h"
#include "bookmarks/sync/bookmarkservice.h"
#include "bookmarks/view/bookmarkviewerwidget.h"
#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "mock_http_server.h"
#include "test_environment.h"
#include "support/test_support.h"

#include <common-qt/widgets.h>
#include <common-qt/tag_chip_editor.h>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QElapsedTimer>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QSignalSpy>
#include <QScrollBar>
#include <QListView>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

static BookmarkEntry makeBookmark(const QString &title, const QString &url, const QString &folder,
                                  qint64 dateAdded) {
  BookmarkEntry entry;
  entry.title = title;
  entry.url = url;
  entry.folderPath = folder;
  entry.titleLower = title.toCaseFolded();
  entry.urlLower = url.toCaseFolded();
  entry.folderLower = folder.toCaseFolded();
  entry.dateAdded = dateAdded;
  return entry;
}

struct BookmarkSpec {
  QString title;
  QString imdbId;
  qint64 dateAdded = 0;
};

struct ImportedShow {
  QString id;
  QString title;
  QString notes;
};

static bool writeAnimeBookmarks(const QString &path, const QList<BookmarkSpec> &items) {
  QJsonArray children;
  for (const auto &item : items) {
    if (!seedPosterCache(item.imdbId)) {
      return false;
    }
    QJsonObject entry{{"type", "url"},
                      {"name", item.title},
                      {"url", "https://www.imdb.com/title/" + item.imdbId + "/"}};
    if (item.dateAdded > 0) {
      entry.insert("date_added", QString::number(item.dateAdded));
    }
    children.append(entry);
  }
  const QJsonObject folder = {{"type", "folder"}, {"name", "anime"}, {"children", children}};
  const QJsonObject root = {{"roots", QJsonObject{{"bookmark_bar", folder}}}};
  return writeTestFile(path, QJsonDocument(root).toJson(QJsonDocument::Compact));
}

static void connectImportSpy(BookmarkImportDialog &dialog, QList<ImportedShow> &out) {
  QObject::connect(&dialog, &BookmarkImportDialog::importShow, &dialog,
                   [&out](const QString &id, const QString &title, std::optional<quint32>, bool,
                          bool, const QString &notes, const QStringList &) {
                     out.append({id, title, notes});
                   });
}

static QStringList listTexts(const QListWidget *list) {
  QStringList texts;
  for (int i = 0; i < list->count(); ++i) {
    texts.append(list->item(i)->text());
  }
  return texts;
}

static QStringList listIds(const QListWidget *list) {
  QStringList ids;
  for (int i = 0; i < list->count(); ++i) {
    ids.append(list->item(i)->data(Qt::UserRole).toString());
  }
  return ids;
}

static QPushButton *findImportButton(QWidget &dialog) {
  for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
    if (button->text() == "Import to Watchlist") {
      return button;
    }
  }
  return nullptr;
}

static Config configWithWatchlistDir(const QString &directory) {
  Config config;
  config.watchlistDir = directory + "/watchlist";
  QDir().mkpath(config.watchlistDir);
  return config;
}

static bool readLocalMessage(QLocalSocket *socket, QByteArray &buffer, const QString &type,
                             QJsonObject *message) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < 5000) {
    buffer += socket->readAll();
    while (true) {
      const qsizetype newline = buffer.indexOf('\n');
      if (newline < 0)
        break;
      const QByteArray line = buffer.left(newline).trimmed();
      buffer.remove(0, newline + 1);
      const QJsonDocument document = QJsonDocument::fromJson(line);
      if (document.isObject() &&
          document.object().value(QStringLiteral("type")).toString() == type) {
        if (message)
          *message = document.object();
        return true;
      }
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    QTest::qWait(10);
  }
  return false;
}

class EnvironmentVariableGuard {
public:
  explicit EnvironmentVariableGuard(const char *name)
      : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {}
  ~EnvironmentVariableGuard() {
    if (m_wasSet)
      qputenv(m_name.constData(), m_previous);
    else
      qunsetenv(m_name.constData());
  }

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

/// Bookmark library, viewer and importer behavior, including provider metadata merge.
class BookmarksTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void filtersCaseInsensitivelyAcrossSelectedFields();
  void sortsStablyAndFiltersLargeCollections();
  void bookmarkOperationJsonRoundTrips();
  void bookmarkResultAcceptsManagedMetadataString();
  void bookmarkOutboxReloadSkipsUnchangedJournal();
  void bookmarkOutboxPreservesFutureFieldsWhileAppending();
  void bookmarkOutboxPersistsPendingAndInFlightBatches();
  void bookmarkJournalSharesEventsButOnlyOriginCanDispatch();
  void bookmarkJournalReloadsRemoteEventsAndKeepsHistory();
  void bookmarkJournalPreservesMalformedCommittedLines();
  void bookmarkJournalPreservesIncompleteTailWhenAppending();
  void bookmarkServicePollsRemoteBookmarkEvents();
  void bookmarkOutboxRecoversInFlightDeleteAsPending();
  void bookmarkOutboxIgnoresDuplicateOperationIds();
  void bookmarkOutboxPersistenceFailureDoesNotCommitMemory();
  void bookmarkOutboxQuarantinesLegacyProfilelessOperations();
  void bookmarkOutboxPreservesMalformedFile();
  void bookmarkOutboxMarksUnansweredCreateAmbiguous();
  void bookmarkServiceRecoversDisconnectAndContinuesNextBatch();
  void bookmarkViewerDeletesWithoutConfirmationAndPreservesScroll();
  void bookmarkServiceAcceptsLateResultWithoutClearingNewBatch();
  void bookmarkServiceRejectsUnverifiedOrManagedDeletionTargets();
  void duplicateMediaCandidatesPreserveBookmarkInstances();
  void bookmarkImportDeletesOnlyAfterSuccessfulWatchlistImport();
  void bookmarkImportDeleteSourceFocusesAdjacentItemAndPreservesScroll();
  void bookmarkImportDeleteSourceKeepsMultiSourceCandidateSelected();
  void bookmarkOutboxKeepsConfirmedDeletesHidden();
  void bookmarkOutboxRevealsDeleteStillPresentInNewSnapshot();
  void bookmarkOutboxKeepsFailedCreateVisible();
  void extractsCandidatesFromBookmarksMatchingConfiguredFolders();
  void animeFolderTagWinsOverProviderGenres();
  void bookmarkImportMergesProviderGenresWithFolderTag();
  void bookmarkImportTitlesAreEditableAndImportedWithoutIds();
  void bookmarkImportPressingEnterImportsCandidate();
  void bookmarkImportDoesNotDuplicateNeighbourTitlesAfterImport();
  void bookmarkImportKeepsListAndDetailsConsistentWhileImportingAll();
  void bookmarkImportClearsNotesAfterImport();
  void bookmarkImportSplitsTvSeriesTitleAndPopulatesNotes();
  void bookmarkImportIgnoredItemsMarkedAndSortedToBottom();
  void bookmarkImportRightClickTogglesIgnoreAndPersists();
  void bookmarkImportIgnoredItemsCanBeImportedNormally();
  void bookmarkImportKeyboardNavigationUpDownAndTabRight();
  void bookmarkImportExcludesTitlesAlreadyInWatchlistFolder();
  void bookmarkImportSortsLatestAddedFirst();
  void bookmarkImportKeepsCandidateAndNotesUntilTheDaemonConfirms();
  void bookmarkImportControllerOwnsDraftsIgnoredAndNoClientFlow();
};

void BookmarksTest::filtersCaseInsensitivelyAcrossSelectedFields() {
  BookmarkModel model;
  installModelTester(&model);
  model.setEntries({
      makeBookmark("Alpha beans", "https://shop.invalid/docs/beans", "Work / Docs", 3),
      makeBookmark("Alpha", "https://shop.invalid/docs", "Work", 2),
      makeBookmark("Other", "https://shop.invalid/other", "Docs", 1),
  });

  model.setFilter(QStringLiteral("ALPHA docs"), true, false, true);
  QCOMPARE(model.matchedCount(), 1);
  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           QStringLiteral("Alpha beans"));
  QCOMPARE(model.data(model.index(0, 0), BookmarkModel::UrlRole).toString(),
           QStringLiteral("https://shop.invalid/docs/beans"));
  QCOMPARE(model.data(model.index(0, 0), BookmarkModel::FolderRole).toString(),
           QStringLiteral("Work / Docs"));

  model.setFilter(QStringLiteral("ALPHA docs"), true, true, false);
  QCOMPARE(model.matchedCount(), 2);
  model.setFilter(QStringLiteral("ALPHA docs"), false, false, false);
  QCOMPARE(model.rowCount(), 0);
}

void BookmarksTest::bookmarkOperationJsonRoundTrips() {
  BookmarkBridge::Operation create;
  create.operationId = QStringLiteral("create-1");
  create.profileId = QStringLiteral("profile-1");
  create.action = BookmarkBridge::Action::Create;
  create.url = QStringLiteral("https://example.com/CaseSensitive");
  create.title = QStringLiteral("Example");

  const auto decodedValue = BookmarkBridge::Operation::fromJson(create.toJson());
  QVERIFY(decodedValue.has_value());
  const BookmarkBridge::Operation decoded = *decodedValue;
  QCOMPARE(decoded.operationId, create.operationId);
  QVERIFY(decoded.action == BookmarkBridge::Action::Create);
  QCOMPARE(decoded.url, create.url);
  QCOMPARE(decoded.title, create.title);
  QJsonObject extendedOperation = create.toJson();
  extendedOperation.insert(QStringLiteral("future_operation_field"),
                           QJsonObject{{QStringLiteral("nested"), true}});
  QVERIFY(!BookmarkBridge::Operation::fromJson(extendedOperation).has_value());
  const auto persistedOperation = BookmarkBridge::Operation::fromJson(
      extendedOperation, nullptr, false, false, true);
  QVERIFY(persistedOperation.has_value());
  QCOMPARE(persistedOperation->toJson().value(QStringLiteral("future_operation_field")),
           extendedOperation.value(QStringLiteral("future_operation_field")));
  QVERIFY(!BookmarkBridge::Operation::fromJson(
               QJsonObject{{QStringLiteral("operation_id"), QStringLiteral("bad-action")},
                           {QStringLiteral("profile_id"), QStringLiteral("profile-1")},
                           {QStringLiteral("action"), QStringLiteral("create")},
                           {QStringLiteral("url"), QStringLiteral("https://example.com")},
                           {QStringLiteral("bookmark_id"), QStringLiteral("stale-id")}})
               .has_value());
  QVERIFY(!BookmarkBridge::Operation::fromJson(
               QJsonObject{{QStringLiteral("operation_id"), QStringLiteral("unknown-action")},
                           {QStringLiteral("profile_id"), QStringLiteral("profile-1")},
                           {QStringLiteral("action"), QStringLiteral("duplicate")}})
               .has_value());

  BookmarkBridge::Operation remove;
  remove.operationId = QStringLiteral("delete-1");
  remove.profileId = QStringLiteral("profile-1");
  remove.action = BookmarkBridge::Action::Delete;
  remove.bookmarkId = QStringLiteral("42");
  remove.parentId = QStringLiteral("1");
  remove.expectedDateAddedMs = 1700000000000;
  const QJsonObject removeJson = remove.toJson();
  QCOMPARE(removeJson.value(QStringLiteral("action")).toString(), QStringLiteral("delete"));
  QCOMPARE(removeJson.value(QStringLiteral("bookmark_id")).toString(), QStringLiteral("42"));

  const QJsonObject resultJson{
      {QStringLiteral("operation_id"), QStringLiteral("create-1")},
      {QStringLiteral("profile_id"), QStringLiteral("profile-1")},
      {QStringLiteral("status"), QStringLiteral("applied")},
      {QStringLiteral("bookmark"),
       QJsonObject{{QStringLiteral("id"), QStringLiteral("9")},
                   {QStringLiteral("parent_id"), QStringLiteral("2")},
                   {QStringLiteral("title"), QStringLiteral("Example")},
                   {QStringLiteral("url"), QStringLiteral("https://example.com/CaseSensitive")},
                   {QStringLiteral("syncing"), true},
                   {QStringLiteral("date_added_ms"), 1700000000000.0}}}};
  const auto resultValue = BookmarkBridge::Result::fromJson(resultJson);
  QVERIFY(resultValue.has_value());
  const BookmarkBridge::Result result = *resultValue;
  QVERIFY(result.status == BookmarkBridge::Status::Applied);
  QCOMPARE(result.bookmark.id, QStringLiteral("9"));
  QCOMPARE(result.bookmark.parentId, QStringLiteral("2"));
  QVERIFY(result.bookmark.syncing);
  QCOMPARE(result.bookmark.dateAdded, 1700000000000);
}

void BookmarksTest::bookmarkResultAcceptsManagedMetadataString() {
  const QJsonObject resultJson{
      {QStringLiteral("operation_id"), QStringLiteral("op-managed")},
      {QStringLiteral("profile_id"), QStringLiteral("profile-a")},
      {QStringLiteral("status"), QStringLiteral("applied")},
      {QStringLiteral("bookmark"),
       QJsonObject{{QStringLiteral("id"), QStringLiteral("bookmark-a")},
                   {QStringLiteral("parent_id"), QStringLiteral("folder-a")},
                   {QStringLiteral("title"), QStringLiteral("Example")},
                   {QStringLiteral("url"), QStringLiteral("https://example.com")},
                   {QStringLiteral("unmodifiable"), QStringLiteral("managed")},
                   {QStringLiteral("unmodifiable_known"), true}}}};
  QString error;
  const auto parsed = BookmarkBridge::Result::fromJson(resultJson, &error);
  QVERIFY2(parsed.has_value(), qPrintable(error));
  QVERIFY(parsed->bookmark.unmodifiable);
  QVERIFY(parsed->bookmark.unmodifiableKnown);

  const QJsonObject invalidBookmark{
      {QStringLiteral("id"), QStringLiteral("bookmark-a")},
      {QStringLiteral("parent_id"), QStringLiteral("folder-a")},
      {QStringLiteral("profile_id"), QStringLiteral("profile-a")},
      {QStringLiteral("url"), QStringLiteral("https://example.com")},
      {QStringLiteral("unmodifiable"), 1}};
  QVERIFY(!BookmarkBridge::bookmarkObjectIsValid(invalidBookmark, &error));
  QVERIFY(!error.isEmpty());
}

void BookmarksTest::bookmarkOutboxReloadSkipsUnchangedJournal() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));
  BookmarkOutbox outbox(QString(), journalDirectory, QStringLiteral("node-a"));
  BookmarkBridge::Operation operation;
  operation.operationId = QStringLiteral("create-reload-cache");
  operation.profileId = QStringLiteral("profile-a");
  operation.action = BookmarkBridge::Action::Create;
  operation.url = QStringLiteral("https://example.com/cache");
  operation.title = QStringLiteral("Cache");
  QVERIFY(outbox.enqueue({operation}));

  bool changed = true;
  QVERIFY(outbox.reload(&changed));
  QVERIFY(!changed);
  QCOMPARE(outbox.entries().size(), 1);

  // Unchanged size+mtime must hit the cache instead of re-parsing the journal.
  const QString path =
      QDir(journalDirectory).filePath(QStringLiteral("node-a.jsonl"));
  const QDateTime originalModified = QFileInfo(path).lastModified();
  {
    QFile journal(path);
    QVERIFY(journal.open(QIODevice::ReadWrite));
    QVERIFY(journal.seek(0));
    QCOMPARE(journal.write("X", 1), 1);
  }
  const auto setModified = [&path](const QDateTime &when) {
    QFile journal(path);
    return journal.open(QIODevice::ReadWrite) &&
           journal.setFileTime(when, QFileDevice::FileModificationTime);
  };
  QVERIFY(setModified(originalModified));
  QVERIFY(outbox.reload(&changed));
  QVERIFY(!changed);
  QCOMPARE(outbox.entries().size(), 1);

  // A newer timestamp invalidates the cache and surfaces the malformed line.
  QVERIFY(setModified(originalModified.addSecs(5)));
  QVERIFY(!outbox.reload(&changed));
  QVERIFY(!outbox.isUsable());
}

void BookmarksTest::bookmarkOutboxPreservesFutureFieldsWhileAppending() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("events"));
  const QString nodeId = QStringLiteral("future-field-node");
  const QString journalPath = journalDirectory + QLatin1Char('/') + nodeId +
                              QStringLiteral(".jsonl");

  BookmarkBridge::Operation operation;
  operation.operationId = QStringLiteral("future-op");
  operation.profileId = QStringLiteral("profile-1");
  operation.action = BookmarkBridge::Action::Create;
  operation.url = QStringLiteral("https://example.com/future");
  operation.title = QStringLiteral("Future");
  {
    BookmarkOutbox outbox(QString(), journalDirectory, nodeId);
    QVERIFY(outbox.enqueue({operation}));
  }

  QFile journal(journalPath);
  QVERIFY(journal.open(QIODevice::ReadOnly));
  const QByteArray originalLine = journal.readLine().trimmed();
  journal.close();
  QJsonObject originalEvent =
      QJsonDocument::fromJson(originalLine).object();
  originalEvent.insert(QStringLiteral("future_event_field"),
                       QJsonObject{{QStringLiteral("preserved"), true}});
  QJsonArray eventEntries = originalEvent.value(QStringLiteral("entries")).toArray();
  QJsonObject entry = eventEntries.first().toObject();
  entry.insert(QStringLiteral("future_entry_field"), QStringLiteral("keep"));
  QJsonObject operationJson = entry.value(QStringLiteral("operation")).toObject();
  operationJson.insert(QStringLiteral("future_operation_field"), 17);
  entry.insert(QStringLiteral("operation"), operationJson);
  eventEntries[0] = entry;
  originalEvent.insert(QStringLiteral("entries"), eventEntries);
  QVERIFY(journal.open(QIODevice::WriteOnly | QIODevice::Truncate));
  journal.write(QJsonDocument(originalEvent).toJson(QJsonDocument::Compact) + '\n');
  journal.close();

  BookmarkOutbox outbox(QString(), journalDirectory, nodeId);
  QVERIFY2(outbox.isUsable(), qPrintable(outbox.lastError()));
  QVERIFY(outbox.markApplying({operation.operationId}));

  QVERIFY(journal.open(QIODevice::ReadOnly));
  const QByteArray firstLine = journal.readLine().trimmed();
  const QJsonObject storedEvent = QJsonDocument::fromJson(firstLine).object();
  QCOMPARE(storedEvent.value(QStringLiteral("future_event_field")),
           originalEvent.value(QStringLiteral("future_event_field")));
  const QJsonObject appendedEvent =
      QJsonDocument::fromJson(journal.readLine()).object();
  journal.close();
  const QJsonObject appendedEntry =
      appendedEvent.value(QStringLiteral("entries")).toArray().first().toObject();
  QCOMPARE(appendedEntry.value(QStringLiteral("future_entry_field")).toString(),
           QStringLiteral("keep"));
  QCOMPARE(appendedEntry.value(QStringLiteral("operation")).toObject()
               .value(QStringLiteral("future_operation_field")).toInt(),
           17);
}

void BookmarksTest::bookmarkOutboxPersistsPendingAndInFlightBatches() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("bookmark_outbox.json"));

  BookmarkBridge::Operation first;
  first.operationId = QStringLiteral("op-1");
  first.profileId = QStringLiteral("profile-1");
  first.action = BookmarkBridge::Action::Create;
  first.url = QStringLiteral("https://example.com/new");
  first.title = QStringLiteral("New");
  BookmarkBridge::Operation second = first;
  second.operationId = QStringLiteral("op-2");

  {
    BookmarkOutbox outbox(path);
    QVERIFY(outbox.enqueue({first, second}));
    QCOMPARE(outbox.pendingBatch(QStringLiteral("profile-1")).size(), 2);
    QVERIFY(outbox.markApplying({QStringLiteral("op-1")}));
    QCOMPARE(outbox.pendingBatch(QStringLiteral("profile-1")).size(), 1);
  }

  {
    BookmarkOutbox outbox(path);
    QCOMPARE(outbox.entries().size(), 2);
    // A dispatched create is ambiguous after a process restart and must not
    // be sent again. The untouched operation remains eligible for dispatch.
    QVERIFY(outbox.entries().first().status == BookmarkBridge::Status::OutcomeUnknown);
    QCOMPARE(outbox.pendingBatch(QStringLiteral("profile-1")).size(), 1);
    BookmarkBridge::Result result;
    result.operationId = QStringLiteral("op-1");
    result.profileId = QStringLiteral("profile-1");
    result.status = BookmarkBridge::Status::Applied;
    result.bookmark.id = QStringLiteral("77");
    result.bookmark.parentId = QStringLiteral("2");
    result.bookmark.title = QStringLiteral("New");
    result.bookmark.url = QStringLiteral("https://example.com/new");
    result.bookmark.profileId = QStringLiteral("profile-1");
    QVERIFY(outbox.applyResult(result, 2));
    QCOMPARE(outbox.pendingBatch(QStringLiteral("profile-1")).size(), 1);
    QVERIFY(outbox.entries().first().resultBookmark.has_value());
    QCOMPARE(outbox.entries().first().resultBookmark->id, QStringLiteral("77"));
  }

  BookmarkOutbox reloaded(path);
  QCOMPARE(reloaded.entries().size(), 2);
  QCOMPARE(reloaded.pendingBatch(QStringLiteral("profile-1")).size(), 1);
}

void BookmarksTest::bookmarkJournalSharesEventsButOnlyOriginCanDispatch() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));

  BookmarkBridge::Operation create;
  create.operationId = QStringLiteral("origin-create");
  create.profileId = QStringLiteral("profile-a");
  create.action = BookmarkBridge::Action::Create;
  create.url = QStringLiteral("https://example.com/from-a");
  create.title = QStringLiteral("From A");

  BookmarkOutbox origin(QString(), journalDirectory, QStringLiteral("node-a"));
  QVERIFY(origin.enqueue({create}));
  QCOMPARE(origin.pendingBatch(create.profileId), QList<BookmarkBridge::Operation>{create});

  BookmarkOutbox peer(QString(), journalDirectory, QStringLiteral("node-b"));
  QVERIFY(peer.isUsable());
  QCOMPARE(peer.entries().size(), 1);
  QCOMPARE(peer.entries().first().originNodeId, QStringLiteral("node-a"));
  QVERIFY(peer.pendingBatch(create.profileId).isEmpty());
  QString error;
  QVERIFY(!peer.markApplying({create.operationId}, &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(!peer.cancelUnsent(create.operationId));
  QVERIFY(!peer.dismissUnresolved(create.operationId));
  QCOMPARE(peer.entries().first().status, BookmarkBridge::Status::Pending);

  QVERIFY(origin.markApplying({create.operationId}));
  BookmarkBridge::Result result;
  result.operationId = create.operationId;
  result.profileId = create.profileId;
  result.status = BookmarkBridge::Status::Applied;
  result.bookmark.id = QStringLiteral("chrome-id-a");
  result.bookmark.parentId = QStringLiteral("folder-a");
  result.bookmark.profileId = create.profileId;
  result.bookmark.title = create.title;
  result.bookmark.url = create.url;
  QVERIFY(origin.applyResult(result, 2));

  bool changed = false;
  QVERIFY(peer.reload(&changed));
  QVERIFY(changed);
  QCOMPARE(peer.entries().first().status, BookmarkBridge::Status::Applied);
  QCOMPARE(peer.entries().first().originNodeId, QStringLiteral("node-a"));
  QVERIFY(peer.pendingBatch(create.profileId).isEmpty());
}

void BookmarksTest::bookmarkJournalReloadsRemoteEventsAndKeepsHistory() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));
  const QString localJournal =
      QDir(journalDirectory).filePath(QStringLiteral("node-a.jsonl"));
  BookmarkOutbox first(QString(), journalDirectory, QStringLiteral("node-a"));

  BookmarkBridge::Operation remove;
  remove.operationId = QStringLiteral("delete-a");
  remove.profileId = QStringLiteral("profile-a");
  remove.action = BookmarkBridge::Action::Delete;
  remove.bookmarkId = QStringLiteral("bookmark-7");
  remove.parentId = QStringLiteral("folder-2");
  remove.url = QStringLiteral("https://example.com/7");
  remove.title = QStringLiteral("Seven");
  remove.expectedDateAddedMs = 1700000000000;
  QVERIFY(first.enqueue({remove}));
  QVERIFY(first.markApplying({remove.operationId}));

  BookmarkOutbox second(QString(), journalDirectory, QStringLiteral("node-b"));
  QCOMPARE(second.entries().size(), 1);
  QCOMPARE(second.entries().first().status, BookmarkBridge::Status::Applying);
  QVERIFY(second.pendingBatch(remove.profileId).isEmpty());
  QVERIFY(second.cancelUnsent(remove.operationId) == false);

  QFile journal(localJournal);
  QVERIFY(journal.open(QIODevice::ReadOnly));
  const QByteArray contents = journal.readAll();
  journal.close();
  QCOMPARE(contents.count('\n'), 2);
  QVERIFY(contents.contains("\"node_id\":\"node-a\""));
  QVERIFY(contents.contains("\"sequence\":2"));
}

void BookmarksTest::bookmarkJournalPreservesMalformedCommittedLines() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));
  QVERIFY(QDir().mkpath(journalDirectory));
  const QString path = QDir(journalDirectory).filePath(QStringLiteral("node-a.jsonl"));
  const QByteArray original = QByteArrayLiteral("{not valid json}\n");
  QVERIFY(writeTestFile(path, original));

  BookmarkOutbox outbox(QString(), journalDirectory, QStringLiteral("node-a"));
  QVERIFY(!outbox.isUsable());
  QVERIFY(!outbox.lastError().isEmpty());
  QVERIFY(outbox.entries().isEmpty());
  QFile journal(path);
  QVERIFY(journal.open(QIODevice::ReadOnly));
  QCOMPARE(journal.readAll(), original);
}

void BookmarksTest::bookmarkJournalPreservesIncompleteTailWhenAppending() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));
  const QString path = QDir(journalDirectory).filePath(QStringLiteral("node-a.jsonl"));
  BookmarkOutbox outbox(QString(), journalDirectory, QStringLiteral("node-a"));

  BookmarkBridge::Operation first;
  first.operationId = QStringLiteral("first-operation");
  first.profileId = QStringLiteral("profile-a");
  first.url = QStringLiteral("https://example.com/first");
  QVERIFY(outbox.enqueue({first}));

  QFile journal(path);
  QVERIFY(journal.open(QIODevice::WriteOnly | QIODevice::Append));
  const QByteArray torn = QByteArrayLiteral("{\"incomplete\":");
  QCOMPARE(journal.write(torn), qint64(torn.size()));
  QVERIFY(journal.flush());
  journal.close();

  BookmarkBridge::Operation second = first;
  second.operationId = QStringLiteral("second-operation");
  second.url = QStringLiteral("https://example.com/second");
  QVERIFY(outbox.enqueue({second}));
  QCOMPARE(outbox.entries().size(), 2);

  const QFileInfoList recoveryCopies = QDir(journalDirectory).entryInfoList(
      {QStringLiteral("node-a.jsonl.torn-*")}, QDir::Files, QDir::Name);
  QCOMPARE(recoveryCopies.size(), 1);
  QFile recovery(recoveryCopies.first().absoluteFilePath());
  QVERIFY(recovery.open(QIODevice::ReadOnly));
  QCOMPARE(recovery.readAll(), torn);
  QVERIFY(journal.open(QIODevice::ReadOnly));
  QCOMPARE(journal.readAll().count('\n'), 2);
}

void BookmarksTest::bookmarkServicePollsRemoteBookmarkEvents() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config;
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));
  const QString journalDirectory = tempDir.filePath(QStringLiteral("bookmark-events"));
  BookmarkOutbox remote(QString(), journalDirectory, QStringLiteral("remote-host"));
  BookmarkBridge::Operation create;
  create.operationId = QStringLiteral("remote-operation");
  create.profileId = QStringLiteral("remote-profile");
  create.url = QStringLiteral("https://example.com/remote");
  create.title = QStringLiteral("Remote event");
  QVERIFY(remote.enqueue({create}));

  QTRY_COMPARE_WITH_TIMEOUT(service.operations().size(), 1, 3000);
  QCOMPARE(service.operations().first().originNodeId, QStringLiteral("remote-host"));
  QCOMPARE(service.operations().first().status, BookmarkBridge::Status::Pending);
}

void BookmarksTest::bookmarkOutboxRecoversInFlightDeleteAsPending() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("bookmark_outbox.json"));

  BookmarkBridge::Operation remove;
  remove.operationId = QStringLiteral("delete-in-flight");
  remove.profileId = QStringLiteral("profile-1");
  remove.action = BookmarkBridge::Action::Delete;
  remove.bookmarkId = QStringLiteral("42");
  remove.parentId = QStringLiteral("2");
  remove.url = QStringLiteral("https://example.com/item");
  remove.title = QStringLiteral("Item");
  remove.expectedDateAddedMs = 1700000000000;
  {
    BookmarkOutbox outbox(path);
    QVERIFY(outbox.enqueue({remove}));
    QVERIFY(outbox.markApplying({remove.operationId}));
  }

  BookmarkOutbox recovered(path);
  QCOMPARE(recovered.pendingBatch(QStringLiteral("profile-1")),
           QList<BookmarkBridge::Operation>{remove});
}

void BookmarksTest::bookmarkOutboxKeepsConfirmedDeletesHidden() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  BookmarkOutbox outbox(tempDir.filePath(QStringLiteral("bookmark_outbox.json")));

  BookmarkBridge::Operation remove;
  remove.operationId = QStringLiteral("delete-7");
  remove.profileId = QStringLiteral("profile-1");
  remove.action = BookmarkBridge::Action::Delete;
  remove.bookmarkId = QStringLiteral("7");
  remove.parentId = QStringLiteral("1");
  remove.url = QStringLiteral("https://example.com/7");
  remove.title = QStringLiteral("Seven");
  remove.expectedDateAddedMs = 1700000000000;
  QVERIFY(outbox.enqueue({remove}));
  QVERIFY(outbox.markApplying({remove.operationId}));
  QVERIFY(outbox.hiddenDeleteIds().contains(QStringLiteral("7")));

  BookmarkBridge::Result result;
  result.operationId = remove.operationId;
  result.profileId = remove.profileId;
  result.status = BookmarkBridge::Status::Applied;
  QVERIFY(outbox.applyResult(result, 1));
  QVERIFY(outbox.pendingDeleteIds().isEmpty());
  QCOMPARE(outbox.hiddenDeleteIds(), QStringList{QStringLiteral("7")});
  QVERIFY(outbox.reconcileSnapshot(remove.profileId, 2, {}));
  QVERIFY(outbox.hiddenDeleteIds().isEmpty());
}

void BookmarksTest::bookmarkOutboxRevealsDeleteStillPresentInNewSnapshot() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  BookmarkOutbox outbox(tempDir.filePath(QStringLiteral("bookmark_outbox.json")));

  BookmarkBridge::Operation remove;
  remove.operationId = QStringLiteral("delete-visible");
  remove.profileId = QStringLiteral("profile-1");
  remove.action = BookmarkBridge::Action::Delete;
  remove.bookmarkId = QStringLiteral("7");
  remove.parentId = QStringLiteral("1");
  remove.url = QStringLiteral("https://example.com/7");
  remove.title = QStringLiteral("Seven");
  remove.expectedDateAddedMs = 1700000000000;
  QVERIFY(outbox.enqueue({remove}));
  QVERIFY(outbox.markApplying({remove.operationId}));

  BookmarkBridge::Result result;
  result.operationId = remove.operationId;
  result.profileId = remove.profileId;
  result.status = BookmarkBridge::Status::Applied;
  QVERIFY(outbox.applyResult(result, 10));
  QCOMPARE(outbox.hiddenDeleteOperations(remove.profileId).size(), 1);

  QVERIFY(outbox.reconcileSnapshot(remove.profileId, 11, {remove.bookmarkId}));
  QCOMPARE(outbox.entries().first().status, BookmarkBridge::Status::Conflict);
  QVERIFY(outbox.hiddenDeleteOperations(remove.profileId).isEmpty());
}

void BookmarksTest::bookmarkOutboxKeepsFailedCreateVisible() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  BookmarkOutbox outbox(tempDir.filePath(QStringLiteral("bookmark_outbox.json")));

  BookmarkBridge::Operation create;
  create.operationId = QStringLiteral("create-9");
  create.profileId = QStringLiteral("profile-1");
  create.action = BookmarkBridge::Action::Create;
  create.url = QStringLiteral("https://example.com/new");
  QVERIFY(outbox.enqueue({create}));
  QVERIFY(outbox.markApplying({create.operationId}));

  BookmarkBridge::Result failure;
  failure.operationId = create.operationId;
  failure.profileId = create.profileId;
  failure.status = BookmarkBridge::Status::RetryableFailure;
  failure.error = QStringLiteral("Chrome is offline.");
  QVERIFY(outbox.applyResult(failure, 0));
  const QList<BookmarkOutbox::Entry> visible = outbox.unconfirmedCreates();
  QCOMPARE(visible.size(), 1);
  QVERIFY(visible.first().status == BookmarkBridge::Status::RetryableFailure);
}

void BookmarksTest::bookmarkOutboxIgnoresDuplicateOperationIds() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  BookmarkOutbox outbox(tempDir.filePath(QStringLiteral("bookmark_outbox.json")));

  BookmarkBridge::Operation operation;
  operation.operationId = QStringLiteral("same-id");
  operation.profileId = QStringLiteral("profile-1");
  operation.action = BookmarkBridge::Action::Delete;
  operation.bookmarkId = QStringLiteral("5");
  operation.parentId = QStringLiteral("1");
  operation.url = QStringLiteral("https://example.com/5");
  operation.title = QStringLiteral("Five");
  operation.expectedDateAddedMs = 1700000000000;
  QVERIFY(outbox.enqueue({operation}));
  QVERIFY(outbox.enqueue({operation}));
  QCOMPARE(outbox.entries().size(), 1);
  QVERIFY(outbox.markApplying({operation.operationId}));

  BookmarkBridge::Result failure;
  failure.operationId = operation.operationId;
  failure.profileId = operation.profileId;
  failure.status = BookmarkBridge::Status::RetryableFailure;
  QVERIFY(outbox.applyResult(failure, 0));
  QVERIFY(outbox.pendingBatch(operation.profileId).isEmpty());
  QVERIFY(outbox.retry(operation.operationId));
  QCOMPARE(outbox.pendingBatch(operation.profileId).size(), 1);
}

void BookmarksTest::bookmarkOutboxPersistenceFailureDoesNotCommitMemory() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  BookmarkBridge::Operation operation;
  operation.operationId = QStringLiteral("persist-fail");
  operation.profileId = QStringLiteral("profile-1");
  operation.url = QStringLiteral("https://example.com/new");
  operation.title = QStringLiteral("New");

  const QString blockedJournal = tempDir.filePath(QStringLiteral("journal-blocker"));
  QVERIFY(writeTestFile(blockedJournal, QByteArrayLiteral("not a directory")));
  BookmarkOutbox enqueueFailure(QString(), blockedJournal, QStringLiteral("node-a"));
  QString error;
  QVERIFY(!enqueueFailure.enqueue({operation}, &error));
  QVERIFY(!error.isEmpty());
  QVERIFY(enqueueFailure.entries().isEmpty());
  QVERIFY(enqueueFailure.pendingBatch(operation.profileId).isEmpty());

  const QString journalDirectory = tempDir.filePath(QStringLiteral("outbox-events"));
  BookmarkOutbox applyingFailure(QString(), journalDirectory, QStringLiteral("node-b"));
  QVERIFY(applyingFailure.enqueue({operation}));
  const QString journalPath = QDir(journalDirectory).filePath(QStringLiteral("node-b.jsonl"));
  QVERIFY(QFile::remove(journalPath));
  QVERIFY(QDir().mkdir(journalPath));
  QVERIFY(!applyingFailure.markApplying({operation.operationId}, &error));
  QCOMPARE(applyingFailure.entries().first().status, BookmarkBridge::Status::Pending);
  QVERIFY(applyingFailure.pendingBatch(operation.profileId).isEmpty());
}

void BookmarksTest::bookmarkOutboxQuarantinesLegacyProfilelessOperations() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("bookmark_outbox.json"));
  const QJsonObject operation{{QStringLiteral("operation_id"), QStringLiteral("legacy-create")},
                              {QStringLiteral("action"), QStringLiteral("create")},
                              {QStringLiteral("url"), QStringLiteral("https://example.com")},
                              {QStringLiteral("title"), QStringLiteral("Example")}};
  const QJsonObject entry{{QStringLiteral("operation"), operation},
                          {QStringLiteral("status"), QStringLiteral("pending")},
                          {QStringLiteral("queued_at_ms"), 1000}};
  const QJsonObject legacyDelete{
      {QStringLiteral("operation"),
       QJsonObject{{QStringLiteral("operation_id"), QStringLiteral("legacy-delete")},
                   {QStringLiteral("action"), QStringLiteral("delete")},
                   {QStringLiteral("bookmark_id"), QStringLiteral("7")},
                   {QStringLiteral("parent_id"), QStringLiteral("2")},
                   {QStringLiteral("url"), QStringLiteral("https://example.com/old")},
                   {QStringLiteral("expected_date_added_ms"), 1700000000000.0}}},
      {QStringLiteral("status"), QStringLiteral("pending")},
      {QStringLiteral("queued_at_ms"), 1001}};
  const QJsonObject legacyAppliedCreate{
      {QStringLiteral("operation"),
       QJsonObject{{QStringLiteral("operation_id"), QStringLiteral("legacy-applied")},
                   {QStringLiteral("action"), QStringLiteral("create")},
                   {QStringLiteral("bookmark_id"), QStringLiteral("77")},
                   {QStringLiteral("parent_id"), QStringLiteral("2")},
                   {QStringLiteral("url"), QStringLiteral("https://example.com/done")},
                   {QStringLiteral("title"), QStringLiteral("Done")}}},
      {QStringLiteral("status"), QStringLiteral("applied")},
      {QStringLiteral("queued_at_ms"), 1002}};
  const QJsonObject root{{QStringLiteral("version"), 1},
                         {QStringLiteral("future_metadata"),
                          QJsonObject{{QStringLiteral("preserved"), true}}},
                         {QStringLiteral("operations"),
                          QJsonArray{entry, legacyDelete, legacyAppliedCreate}}};
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  file.close();

  BookmarkOutbox outbox(path);
  QVERIFY(outbox.isUsable());
  QCOMPARE(outbox.entries().size(), 3);
  QCOMPARE(outbox.entries().first().status, BookmarkBridge::Status::NeedsReview);
  QVERIFY(outbox.entries().first().operation.profileId.isEmpty());
  QVERIFY(outbox.pendingBatch(QStringLiteral("new-profile")).isEmpty());
  QCOMPARE(outbox.entries().at(1).status, BookmarkBridge::Status::NeedsReview);
  QVERIFY(outbox.entries().at(1).operation.title.isEmpty());
  QCOMPARE(outbox.entries().at(2).status, BookmarkBridge::Status::Applied);
  QVERIFY(outbox.entries().at(2).operation.bookmarkId.isEmpty());

  BookmarkOutbox reloaded(path);
  QVERIFY(reloaded.isUsable());
  QCOMPARE(reloaded.entries().size(), 3);
  QVERIFY(reloaded.pendingBatch(QStringLiteral("new-profile")).isEmpty());

  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), QJsonDocument(root).toJson(QJsonDocument::Compact));
  file.close();
  const QString journalPath = QDir(tempDir.filePath(QStringLiteral("bookmark-events")))
                                  .filePath(BookmarkOutbox::localNodeId() +
                                            QStringLiteral(".jsonl"));
  QFile migratedJournal(journalPath);
  QVERIFY(migratedJournal.open(QIODevice::ReadOnly));
  QCOMPARE(migratedJournal.readAll().count('\n'), 1);
}

void BookmarksTest::bookmarkOutboxPreservesMalformedFile() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("bookmark_outbox.json"));
  const QByteArray original = QByteArrayLiteral("{not valid json");
  QVERIFY(writeTestFile(path, original));

  BookmarkOutbox outbox(path);
  QVERIFY(!outbox.isUsable());
  QVERIFY(!outbox.lastError().isEmpty());
  QVERIFY(outbox.entries().isEmpty());
  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), original);
}

void BookmarksTest::bookmarkOutboxMarksUnansweredCreateAmbiguous() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  BookmarkOutbox outbox(tempDir.filePath(QStringLiteral("bookmark_outbox.json")));
  BookmarkBridge::Operation create;
  create.operationId = QStringLiteral("unknown-create");
  create.profileId = QStringLiteral("profile-1");
  create.url = QStringLiteral("https://example.com/new");
  QVERIFY(outbox.enqueue({create}));
  QVERIFY(outbox.markApplying({create.operationId}));
  QVERIFY(outbox.markUnanswered({create.operationId}, QStringLiteral("response timed out")));
  QCOMPARE(outbox.entries().first().status, BookmarkBridge::Status::OutcomeUnknown);
  QVERIFY(outbox.pendingBatch(create.profileId).isEmpty());
  QVERIFY(!outbox.retry(create.operationId));
}

void BookmarksTest::bookmarkServiceRecoversDisconnectAndContinuesNextBatch() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer server;
  QVERIFY(server.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config;
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));
  const QString profileId = QStringLiteral("profile-bridge-test");
  auto sendSnapshot = [&profileId](QLocalSocket *socket, quint64 session, quint64 revision) {
    const QByteArray line = QJsonDocument(
                                QJsonObject{{QStringLiteral("type"), QStringLiteral("bookmarks_snapshot")},
                                            {QStringLiteral("bridge_connected"), true},
                                            {QStringLiteral("initialized"), true},
                                            {QStringLiteral("profile_id"), profileId},
                                            {QStringLiteral("session_id"),
                                             static_cast<double>(session)},
                                            {QStringLiteral("revision"),
                                             static_cast<double>(revision)},
                                            {QStringLiteral("bookmarks"), QJsonArray{}},
                                            {QStringLiteral("folders"), QJsonArray{}}})
                                .toJson(QJsonDocument::Compact) + '\n';
    return socket->write(line) == line.size() && socket->flush();
  };

  QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
  QLocalSocket *firstConnection = server.nextPendingConnection();
  QVERIFY(firstConnection);
  QByteArray firstBuffer;
  QJsonObject hello;
  QVERIFY(readLocalMessage(firstConnection, firstBuffer, QStringLiteral("hello"), &hello));
  QCOMPARE(hello.value(QStringLiteral("role")).toString(), QStringLiteral("client"));
  QVERIFY(sendSnapshot(firstConnection, 1, 1));
  QTRY_VERIFY_WITH_TIMEOUT(service.isBrowserConnected() && service.hasAuthoritativeSnapshot(),
                           3000);

  QStringList operationIds;
  for (int i = 0; i < 101; ++i) {
    QString error;
    const QString id = service.enqueueCreate(
        QStringLiteral("https://example.com/%1").arg(i), QStringLiteral("Bookmark %1").arg(i),
        &error);
    QVERIFY2(!id.isEmpty(), qPrintable(error));
    operationIds.append(id);
  }

  QJsonObject firstBatch;
  QVERIFY(readLocalMessage(firstConnection, firstBuffer, QStringLiteral("bookmarks_apply"),
                           &firstBatch));
  QCOMPARE(firstBatch.value(QStringLiteral("operations")).toArray().size(), 100);
  QCOMPARE(firstBatch.value(QStringLiteral("profile_id")).toString(), profileId);
  QCOMPARE(static_cast<quint64>(firstBatch.value(QStringLiteral("session_id")).toDouble()),
           quint64(1));
  firstConnection->abort();

  auto hasExpectedRecovery = [&service, &operationIds]() {
    const QList<BookmarkOutbox::Entry> entries = service.operations();
    return entries.size() == 101 &&
           entries.first().status == BookmarkBridge::Status::OutcomeUnknown &&
           entries.at(99).status == BookmarkBridge::Status::OutcomeUnknown &&
           entries.last().status == BookmarkBridge::Status::Pending &&
           entries.last().operation.operationId == operationIds.last();
  };
  QTRY_VERIFY_WITH_TIMEOUT(hasExpectedRecovery(), 3000);

  QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 5000);
  QLocalSocket *secondConnection = server.nextPendingConnection();
  QVERIFY(secondConnection);
  QByteArray secondBuffer;
  QVERIFY(readLocalMessage(secondConnection, secondBuffer, QStringLiteral("hello"), nullptr));
  QVERIFY(sendSnapshot(secondConnection, 2, 2));
  QTRY_VERIFY_WITH_TIMEOUT(service.isBrowserConnected() && service.sessionId() == 2, 3000);

  QJsonObject secondBatch;
  QVERIFY(readLocalMessage(secondConnection, secondBuffer, QStringLiteral("bookmarks_apply"),
                           &secondBatch));
  const QJsonArray remaining = secondBatch.value(QStringLiteral("operations")).toArray();
  QCOMPARE(remaining.size(), 1);
  QCOMPARE(remaining.first().toObject().value(QStringLiteral("operation_id")).toString(),
           operationIds.last());
  secondConnection->abort();
}

void BookmarksTest::bookmarkViewerDeletesWithoutConfirmationAndPreservesScroll() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer server;
  QVERIFY(server.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config;
  config.bookmarksPath = tempDir.filePath(QStringLiteral("offline-bookmarks.json"));
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));
  BookmarkViewerWidget viewer(config, &service);
  viewer.resize(1200, 700);
  viewer.show();

  QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
  QLocalSocket *connection = server.nextPendingConnection();
  QVERIFY(connection);
  QByteArray buffer;
  QVERIFY(readLocalMessage(connection, buffer, QStringLiteral("hello"), nullptr));

  const QString profileId = QStringLiteral("profile-scroll-test");
  auto makeSnapshot = [&profileId](quint64 revision) {
    QJsonArray bookmarks;
    for (int i = 0; i < 200; ++i) {
      bookmarks.append(QJsonObject{
          {QStringLiteral("id"), QStringLiteral("bookmark-%1").arg(i)},
          {QStringLiteral("parent_id"), QStringLiteral("other-folder")},
          {QStringLiteral("title"), QStringLiteral("Bookmark %1").arg(i)},
          {QStringLiteral("url"), QStringLiteral("https://example.com/%1").arg(i)},
          {QStringLiteral("folder_path"), QStringLiteral("Other bookmarks")},
          {QStringLiteral("date_added_ms"), 1700000000000.0 + i},
          {QStringLiteral("syncing"), true},
          {QStringLiteral("unmodifiable"), false},
          {QStringLiteral("unmodifiable_known"), true}});
    }
    return QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("bookmarks_snapshot")},
        {QStringLiteral("bridge_connected"), true},
        {QStringLiteral("initialized"), true},
        {QStringLiteral("profile_id"), profileId},
        {QStringLiteral("session_id"), 1},
        {QStringLiteral("revision"), static_cast<double>(revision)},
        {QStringLiteral("bookmarks"), bookmarks},
        {QStringLiteral("folders"), QJsonArray{}}}).toJson(QJsonDocument::Compact) + '\n';
  };

  const QByteArray firstSnapshot = makeSnapshot(1);
  QCOMPARE(connection->write(firstSnapshot), firstSnapshot.size());
  QVERIFY(connection->flush());
  QTRY_VERIFY_WITH_TIMEOUT(service.hasAuthoritativeSnapshot(), 3000);
  auto *list = viewer.findChild<QListView *>();
  QVERIFY(list);
  auto *model = static_cast<BookmarkModel *>(list->model());
  QTRY_COMPARE_WITH_TIMEOUT(model->totalCount(), 200, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(list->verticalScrollBar()->maximum() > 0, 3000);
  const QModelIndex selectedIndex = model->index(110, 0);
  list->setCurrentIndex(selectedIndex);
  list->selectionModel()->select(selectedIndex, QItemSelectionModel::ClearAndSelect |
                                                   QItemSelectionModel::Rows);
  list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum() / 2);
  QApplication::processEvents();
  const int scrollBeforeDelete = list->verticalScrollBar()->value();
  QVERIFY(scrollBeforeDelete > 0);

  bool modalCheckRan = false;
  bool confirmationShown = false;
  QTimer modalCheck;
  modalCheck.setSingleShot(true);
  connect(&modalCheck, &QTimer::timeout, &viewer, [&]() {
    modalCheckRan = true;
    if (QWidget *modal = QApplication::activeModalWidget()) {
      confirmationShown = true;
      if (auto *dialog = qobject_cast<QDialog *>(modal))
        dialog->reject();
    }
  });
  modalCheck.start();
  auto *deleteButton = viewer.findChild<QPushButton *>(QStringLiteral("bookmarkDelete"));
  QVERIFY(deleteButton);
  deleteButton->click();

  QTRY_VERIFY_WITH_TIMEOUT(modalCheckRan, 1000);
  QVERIFY(!confirmationShown);
  QTRY_COMPARE_WITH_TIMEOUT(service.operations().size(), 1, 2000);
  QTRY_COMPARE_WITH_TIMEOUT(model->totalCount(), 199, 2000);
  QCOMPARE(list->verticalScrollBar()->value(), scrollBeforeDelete);
  QVERIFY(list->currentIndex().isValid());
  QCOMPARE(model->entryAt(list->currentIndex().row())->id,
           QStringLiteral("bookmark-88"));
  connection->abort();
}

void BookmarksTest::bookmarkServiceAcceptsLateResultWithoutClearingNewBatch() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer server;
  QVERIFY(server.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config;
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));
  const QString profileId = QStringLiteral("profile-late-response-test");
  QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
  QLocalSocket *connection = server.nextPendingConnection();
  QVERIFY(connection);
  QByteArray buffer;
  QJsonObject hello;
  QVERIFY(readLocalMessage(connection, buffer, QStringLiteral("hello"), &hello));
  QCOMPARE(hello.value(QStringLiteral("role")).toString(), QStringLiteral("client"));
  const QByteArray snapshot = QJsonDocument(QJsonObject{
      {QStringLiteral("type"), QStringLiteral("bookmarks_snapshot")},
      {QStringLiteral("bridge_connected"), true},
      {QStringLiteral("initialized"), true},
      {QStringLiteral("profile_id"), profileId},
      {QStringLiteral("session_id"), 91},
      {QStringLiteral("revision"), 1},
      {QStringLiteral("bookmarks"), QJsonArray{}},
      {QStringLiteral("folders"), QJsonArray{}}}).toJson(QJsonDocument::Compact) + '\n';
  QCOMPARE(connection->write(snapshot), snapshot.size());
  QVERIFY(connection->flush());
  QTRY_VERIFY_WITH_TIMEOUT(service.isBrowserConnected(), 3000);

  QString error;
  const QString firstId = service.enqueueCreate(QStringLiteral("https://example.com/late-1"),
                                                QStringLiteral("Late one"), &error);
  QVERIFY2(!firstId.isEmpty(), qPrintable(error));
  QJsonObject firstRequest;
  QVERIFY(readLocalMessage(connection, buffer, QStringLiteral("bookmarks_apply"), &firstRequest));
  const QString firstRequestId = firstRequest.value(QStringLiteral("request_id")).toString();
  QMetaObject::invokeMethod(&service, "onRequestTimeout", Qt::DirectConnection);
  QTRY_COMPARE_WITH_TIMEOUT(service.operations().first().status,
                            BookmarkBridge::Status::OutcomeUnknown, 1000);

  const QString secondId = service.enqueueCreate(QStringLiteral("https://example.com/late-2"),
                                                 QStringLiteral("Late two"), &error);
  QVERIFY2(!secondId.isEmpty(), qPrintable(error));
  QJsonObject secondRequest;
  QVERIFY(readLocalMessage(connection, buffer, QStringLiteral("bookmarks_apply"), &secondRequest));
  const QString secondRequestId = secondRequest.value(QStringLiteral("request_id")).toString();

  const auto sendResult = [connection, &profileId](const QString &requestId,
                                                   const QString &operationId,
                                                   const QString &bookmarkId,
                                                   const QString &title,
                                                   const QString &url) {
    const QByteArray line = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("bookmarks_result")},
        {QStringLiteral("request_id"), requestId},
        {QStringLiteral("profile_id"), profileId},
        {QStringLiteral("session_id"), 91},
        {QStringLiteral("results"), QJsonArray{QJsonObject{
             {QStringLiteral("operation_id"), operationId},
             {QStringLiteral("profile_id"), profileId},
             {QStringLiteral("status"), QStringLiteral("applied")},
             {QStringLiteral("bookmark"), QJsonObject{
                  {QStringLiteral("id"), bookmarkId},
                  {QStringLiteral("parent_id"), QStringLiteral("other-folder")},
                  {QStringLiteral("title"), title},
                  {QStringLiteral("url"), url},
                  {QStringLiteral("date_added_ms"), 1700000000000.0}}}}}}})
                         .toJson(QJsonDocument::Compact) + '\n';
    return connection->write(line) == line.size() && connection->flush();
  };

  QVERIFY(sendResult(firstRequestId, firstId, QStringLiteral("created-1"),
                     QStringLiteral("Late one"), QStringLiteral("https://example.com/late-1")));
  QTRY_VERIFY_WITH_TIMEOUT(std::any_of(service.operations().cbegin(), service.operations().cend(),
                                       [&firstId](const BookmarkOutbox::Entry &entry) {
                                         return entry.operation.operationId == firstId &&
                                                entry.status == BookmarkBridge::Status::Applied;
                                       }), 1000);

  QVERIFY(sendResult(secondRequestId, secondId, QStringLiteral("created-2"),
                     QStringLiteral("Late two"), QStringLiteral("https://example.com/late-2")));
  QTRY_VERIFY_WITH_TIMEOUT(std::any_of(service.operations().cbegin(), service.operations().cend(),
                                       [&secondId](const BookmarkOutbox::Entry &entry) {
                                         return entry.operation.operationId == secondId &&
                                                entry.status == BookmarkBridge::Status::Applied;
                                       }), 1000);
  connection->abort();
}

void BookmarksTest::bookmarkServiceRejectsUnverifiedOrManagedDeletionTargets() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));

  BookmarkEntry bookmark = makeBookmark(QStringLiteral("Title"),
                                        QStringLiteral("https://example.com/title"),
                                        QStringLiteral("Other bookmarks"), 1700000000000);
  bookmark.profileId = QStringLiteral("profile-1");
  bookmark.id = QStringLiteral("bookmark-1");
  bookmark.parentId = QStringLiteral("folder-1");
  QString error;
  QVERIFY(service.enqueueDelete(bookmark, &error).isEmpty());
  QVERIFY(error.contains(QStringLiteral("permission metadata is unavailable")));
  QVERIFY(service.operations().isEmpty());

  bookmark.unmodifiableKnown = true;
  bookmark.unmodifiable = true;
  error.clear();
  QVERIFY(service.enqueueDelete(bookmark, &error).isEmpty());
  QVERIFY(error.contains(QStringLiteral("managed")));
  QVERIFY(service.operations().isEmpty());
}

void BookmarksTest::duplicateMediaCandidatesPreserveBookmarkInstances() {
  BookmarkEntry first = makeBookmark(QStringLiteral("First title"),
                                     QStringLiteral("https://imdb.com/title/tt12345678/"),
                                     QStringLiteral("Anime"), 100);
  first.id = QStringLiteral("bookmark-1");
  first.parentId = QStringLiteral("folder-1");
  first.profileId = QStringLiteral("profile-1");
  BookmarkEntry second = first;
  second.id = QStringLiteral("bookmark-2");
  second.title = QStringLiteral("Second title");
  second.titleLower = second.title.toCaseFolded();
  second.parentId = QStringLiteral("folder-2");
  second.dateAdded = 200;

  const QList<BookmarkCandidate> candidates = bookmarkCandidatesFromEntries(
      {first, second}, {QStringLiteral("anime")}, {});
  QCOMPARE(candidates.size(), 1);
  QCOMPARE(candidates.first().sources.size(), 2);
  QCOMPARE(candidates.first().sources.at(0).bookmarkId, QStringLiteral("bookmark-1"));
  QCOMPARE(candidates.first().sources.at(1).bookmarkId, QStringLiteral("bookmark-2"));
}

void BookmarksTest::bookmarkImportDeletesOnlyAfterSuccessfulWatchlistImport() {
  WatchlistCacheFileGuard cacheGuard;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer bridgeServer;
  QVERIFY(bridgeServer.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  MockHttpServer watchlistServer;
  QVERIFY(watchlistServer.listen(QHostAddress::LocalHost, 0));
  bool refuseImport = true;
  watchlistServer.responseHandler = [&refuseImport](const MockHttpServer::Request &request) {
    if (request.method == "POST" && request.path == "/api/items") {
      return refuseImport
                 ? httpResponse(422, "Unprocessable Entity", R"json({"error":"refused"})json",
                                "Content-Type: application/json\r\n")
                 : jsonResponse("{}");
    }
    if (request.method == "GET" && request.path.startsWith("/api/metadata/preview"))
      return jsonResponse(R"json({"synopsis":"Fixture synopsis","genres":[]})json");
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));
  config.watchlistApiUrl = watchlistServer.apiUrl();
  WatchlistClient client(config);
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));
  const int initialOperationCount = service.operations().size();

  QTRY_VERIFY_WITH_TIMEOUT(bridgeServer.hasPendingConnections(), 3000);
  QLocalSocket *bridge = bridgeServer.nextPendingConnection();
  QVERIFY(bridge);
  QByteArray bridgeBuffer;
  QJsonObject hello;
  QVERIFY(readLocalMessage(bridge, bridgeBuffer, QStringLiteral("hello"), &hello));
  const QString profileId = QStringLiteral("profile-import-test");
  const QByteArray snapshot = QJsonDocument(QJsonObject{
      {QStringLiteral("type"), QStringLiteral("bookmarks_snapshot")},
      {QStringLiteral("bridge_connected"), true},
      {QStringLiteral("initialized"), true},
      {QStringLiteral("profile_id"), profileId},
      {QStringLiteral("session_id"), 101},
      {QStringLiteral("revision"), 1},
      {QStringLiteral("bookmarks"), QJsonArray{QJsonObject{
           {QStringLiteral("id"), QStringLiteral("bookmark-instance-1")},
           {QStringLiteral("parent_id"), QStringLiteral("anime-folder")},
           {QStringLiteral("title"), QStringLiteral("Import ordering title")},
           {QStringLiteral("url"), QStringLiteral("https://imdb.com/title/tt99887766/")},
           {QStringLiteral("folder_path"), QStringLiteral("Bookmarks bar / anime")},
           {QStringLiteral("date_added_ms"), 1700000000000.0},
           {QStringLiteral("syncing"), true},
           {QStringLiteral("unmodifiable"), QJsonValue(QJsonValue::Null)},
           {QStringLiteral("unmodifiable_known"), true}}}},
      {QStringLiteral("folders"), QJsonArray{}}}).toJson(QJsonDocument::Compact) + '\n';
  QCOMPARE(bridge->write(snapshot), snapshot.size());
  QVERIFY(bridge->flush());
  QTRY_VERIFY_WITH_TIMEOUT(service.isBrowserConnected(), 3000);

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(config.resolvedBookmarksPath(), {QStringLiteral("anime")}, {}, {},
                              &catalogue, nullptr, {}, &client, &service);
  connect(&dialog, &BookmarkImportDialog::importShow, &dialog,
          [&client](const QString &id, const QString &title, std::optional<quint32> season,
                    bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                    bool ignored) {
            client.addShow(id, title, season, isMovie, watched, notes, tags, false, ignored);
          });
  QSignalSpy completed(&client, &WatchlistClient::itemAddCompleted);
  QTimer acceptWarning;
  connect(&acceptWarning, &QTimer::timeout, &dialog, []() {
    if (auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
      modal->accept();
  });
  acceptWarning.start(5);

  dialog.show();
  QApplication::processEvents();
  QCOMPARE(dialog.candidateCount(), 1);
  auto *deleteAfterImport = dialog.findChild<QCheckBox *>("bookmarkImportDeleteAfterImport");
  QVERIFY(deleteAfterImport);
  QVERIFY(deleteAfterImport->isEnabled());
  deleteAfterImport->setChecked(true);
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(importButton);

  importButton->click();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
  QVERIFY(!completed.first().at(1).toBool());
  QVERIFY(!completed.first().at(2).toBool());
  QCOMPARE(service.operations().size(), initialOperationCount);
  QCOMPARE(dialog.candidateCount(), 1);

  refuseImport = false;
  importButton->click();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 2, 3000);
  QVERIFY(completed.at(1).at(1).toBool());
  QJsonObject deletionBatch;
  QVERIFY(readLocalMessage(bridge, bridgeBuffer, QStringLiteral("bookmarks_apply"),
                           &deletionBatch));
  const QJsonArray operations = deletionBatch.value(QStringLiteral("operations")).toArray();
  QCOMPARE(operations.size(), 1);
  QCOMPARE(operations.first().toObject().value(QStringLiteral("action")).toString(),
           QStringLiteral("delete"));
  QCOMPARE(operations.first().toObject().value(QStringLiteral("bookmark_id")).toString(),
           QStringLiteral("bookmark-instance-1"));
  QCOMPARE(operations.first().toObject().value(QStringLiteral("profile_id")).toString(),
           profileId);
  QCOMPARE(service.operations().size(), initialOperationCount + 1);
  QCOMPARE(dialog.candidateCount(), 0);
  acceptWarning.stop();
  bridge->abort();
}

static QJsonObject makeBridgeBookmarkJson(const QString &id, const QString &parentId,
                                          const QString &title, const QString &imdbId,
                                          const QString &folderPath, double dateAddedMs) {
  return QJsonObject{
      {QStringLiteral("id"), id},
      {QStringLiteral("parent_id"), parentId},
      {QStringLiteral("title"), title},
      {QStringLiteral("url"), QStringLiteral("https://www.imdb.com/title/%1/").arg(imdbId)},
      {QStringLiteral("folder_path"), folderPath},
      {QStringLiteral("date_added_ms"), dateAddedMs},
      {QStringLiteral("syncing"), true},
      {QStringLiteral("unmodifiable"), false},
      {QStringLiteral("unmodifiable_known"), true}};
}

static bool writeBridgeSnapshot(QLocalSocket *bridge, const QString &profileId, quint64 sessionId,
                                quint64 revision, const QJsonArray &bookmarks) {
  const QByteArray snapshot = QJsonDocument(QJsonObject{
      {QStringLiteral("type"), QStringLiteral("bookmarks_snapshot")},
      {QStringLiteral("bridge_connected"), true},
      {QStringLiteral("initialized"), true},
      {QStringLiteral("profile_id"), profileId},
      {QStringLiteral("session_id"), static_cast<double>(sessionId)},
      {QStringLiteral("revision"), static_cast<double>(revision)},
      {QStringLiteral("bookmarks"), bookmarks},
      {QStringLiteral("folders"), QJsonArray{}}}).toJson(QJsonDocument::Compact) + '\n';
  return bridge->write(snapshot) == snapshot.size() && bridge->flush();
}

void BookmarksTest::bookmarkImportDeleteSourceFocusesAdjacentItemAndPreservesScroll() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer bridgeServer;
  QVERIFY(bridgeServer.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config = configWithWatchlistDir(tempDir.filePath(QStringLiteral("mymedia")));
  config.bookmarksPath = tempDir.filePath(QStringLiteral("offline-bookmarks.json"));
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));

  QTRY_VERIFY_WITH_TIMEOUT(bridgeServer.hasPendingConnections(), 3000);
  QLocalSocket *bridge = bridgeServer.nextPendingConnection();
  QVERIFY(bridge);
  QByteArray bridgeBuffer;
  QVERIFY(readLocalMessage(bridge, bridgeBuffer, QStringLiteral("hello"), nullptr));

  const QString profileId = QStringLiteral("profile-import-delete-scroll");
  QJsonArray bookmarks;
  for (int i = 0; i < 80; ++i) {
    const QString imdbId = QStringLiteral("tt90%1").arg(i, 5, 10, QLatin1Char('0'));
    QVERIFY(seedPosterCache(imdbId));
    bookmarks.append(makeBridgeBookmarkJson(
        QStringLiteral("bookmark-%1").arg(i), QStringLiteral("anime-folder"),
        QStringLiteral("Show %1").arg(i, 2, 10, QLatin1Char('0')), imdbId,
        QStringLiteral("Bookmarks bar / anime"), 1700000000000.0 + i));
  }

  QVERIFY(writeBridgeSnapshot(bridge, profileId, 102, 1, bookmarks));
  QTRY_VERIFY_WITH_TIMEOUT(service.hasAuthoritativeSnapshot(), 3000);

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(config.resolvedBookmarksPath(), {QStringLiteral("anime")}, {}, {},
                              &catalogue, nullptr, {}, nullptr, &service);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>(QStringLiteral("bookmarkImportTitle"));
  auto *deleteSourceBtn =
      dialog.findChild<QPushButton *>(QStringLiteral("bookmarkImportDeleteSource"));
  QVERIFY(list);
  QVERIFY(titleEdit);
  QVERIFY(deleteSourceBtn);
  QCOMPARE(list->count(), 80);
  QTRY_VERIFY_WITH_TIMEOUT(list->verticalScrollBar()->maximum() > 0, 3000);

  const int middleRow = 40;
  list->setCurrentRow(middleRow);
  list->scrollToItem(list->item(middleRow), QAbstractItemView::PositionAtCenter);
  QApplication::processEvents();
  const int scrollBeforeMiddleDelete = list->verticalScrollBar()->value();
  QVERIFY(scrollBeforeMiddleDelete > 0);
  QVERIFY(deleteSourceBtn->isEnabled());

  const QString expectedAdjacentId = list->item(middleRow + 1)->data(Qt::UserRole).toString();
  const QString expectedAdjacentTitle = list->item(middleRow + 1)->text();

  deleteSourceBtn->click();
  QApplication::processEvents();

  QCOMPARE(list->count(), 79);
  QCOMPARE(list->currentRow(), middleRow);
  QVERIFY(list->currentItem());
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), expectedAdjacentId);
  QCOMPARE(list->selectedItems(), QList<QListWidgetItem *>{list->item(middleRow)});
  QCOMPARE(titleEdit->text(), expectedAdjacentTitle);
  QCOMPARE(list->verticalScrollBar()->value(), scrollBeforeMiddleDelete);

  // When Chrome confirms deletion with an updated snapshot, selection and scroll stay intact.
  QJsonArray withoutDeleted;
  for (const QJsonValue &value : bookmarks) {
    if (value.toObject().value(QStringLiteral("id")).toString() != QStringLiteral("bookmark-39")) {
      withoutDeleted.append(value);
    }
  }
  QVERIFY(writeBridgeSnapshot(bridge, profileId, 102, 2, withoutDeleted));
  QTRY_COMPARE_WITH_TIMEOUT(service.snapshotRevision(), quint64(2), 3000);
  QCOMPARE(list->count(), 79);
  QCOMPARE(list->currentRow(), middleRow);
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), expectedAdjacentId);
  QCOMPARE(titleEdit->text(), expectedAdjacentTitle);
  QCOMPARE(list->verticalScrollBar()->value(), scrollBeforeMiddleDelete);

  // Deleting a second item consecutively continues focusing the next adjacent item in place.
  const QString expectedSecondAdjacentId =
      list->item(middleRow + 1)->data(Qt::UserRole).toString();
  const QString expectedSecondAdjacentTitle = list->item(middleRow + 1)->text();
  QVERIFY(deleteSourceBtn->isEnabled());
  deleteSourceBtn->click();
  QApplication::processEvents();
  QCOMPARE(list->count(), 78);
  QCOMPARE(list->currentRow(), middleRow);
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), expectedSecondAdjacentId);
  QCOMPARE(titleEdit->text(), expectedSecondAdjacentTitle);
  QCOMPARE(list->verticalScrollBar()->value(), scrollBeforeMiddleDelete);

  // Deleting the last item focuses the previous adjacent item and stays scrolled at the bottom.
  const int lastRow = list->count() - 1;
  list->setCurrentRow(lastRow);
  list->scrollToItem(list->item(lastRow), QAbstractItemView::PositionAtBottom);
  QApplication::processEvents();
  QVERIFY(list->verticalScrollBar()->value() > 0);
  const QString expectedPrevAdjacentId = list->item(lastRow - 1)->data(Qt::UserRole).toString();
  const QString expectedPrevAdjacentTitle = list->item(lastRow - 1)->text();

  deleteSourceBtn->click();
  QApplication::processEvents();

  QCOMPARE(list->count(), 77);
  QCOMPARE(list->currentRow(), lastRow - 1);
  QVERIFY(list->currentItem());
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), expectedPrevAdjacentId);
  QCOMPARE(list->selectedItems(), QList<QListWidgetItem *>{list->item(lastRow - 1)});
  QCOMPARE(titleEdit->text(), expectedPrevAdjacentTitle);
  QVERIFY(list->verticalScrollBar()->value() > 0);
  QCOMPARE(list->verticalScrollBar()->value(), list->verticalScrollBar()->maximum());

  bridge->abort();
}

void BookmarksTest::bookmarkImportDeleteSourceKeepsMultiSourceCandidateSelected() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString socketPath = tempDir.filePath(QStringLiteral("watchers-media.sock"));
  QLocalServer::removeServer(socketPath);
  QLocalServer bridgeServer;
  QVERIFY(bridgeServer.listen(socketPath));
  EnvironmentVariableGuard socketGuard("WATCHERS_MEDIA_SOCK");
  qputenv("WATCHERS_MEDIA_SOCK", socketPath.toUtf8());

  Config config = configWithWatchlistDir(tempDir.filePath(QStringLiteral("mymedia")));
  config.bookmarksPath = tempDir.filePath(QStringLiteral("offline-bookmarks.json"));
  BookmarkService service(config, tempDir.filePath(QStringLiteral("bookmark-outbox.json")),
                          tempDir.filePath(QStringLiteral("bookmark-profile.json")));

  QTRY_VERIFY_WITH_TIMEOUT(bridgeServer.hasPendingConnections(), 3000);
  QLocalSocket *bridge = bridgeServer.nextPendingConnection();
  QVERIFY(bridge);
  QByteArray bridgeBuffer;
  QVERIFY(readLocalMessage(bridge, bridgeBuffer, QStringLiteral("hello"), nullptr));

  const QString profileId = QStringLiteral("profile-import-multi-source");
  QJsonArray bookmarks;
  for (int i = 0; i < 40; ++i) {
    const QString imdbId = QStringLiteral("tt91%1").arg(i, 5, 10, QLatin1Char('0'));
    QVERIFY(seedPosterCache(imdbId));
    bookmarks.append(makeBridgeBookmarkJson(
        QStringLiteral("bookmark-%1").arg(i), QStringLiteral("anime-folder"),
        QStringLiteral("Series %1").arg(i, 2, 10, QLatin1Char('0')), imdbId,
        QStringLiteral("Bookmarks bar / anime"), 1700000000000.0 + i * 2));
    if (i == 15) {
      bookmarks.append(makeBridgeBookmarkJson(
          QStringLiteral("bookmark-15-older"), QStringLiteral("todo-folder"),
          QStringLiteral("Series 15 duplicate"), imdbId,
          QStringLiteral("Bookmarks bar / TODO_WATCH"), 1700000000000.0 + i * 2 - 1));
    }
  }

  QVERIFY(writeBridgeSnapshot(bridge, profileId, 103, 1, bookmarks));
  QTRY_VERIFY_WITH_TIMEOUT(service.hasAuthoritativeSnapshot(), 3000);

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(config.resolvedBookmarksPath(),
                              {QStringLiteral("anime"), QStringLiteral("TODO_WATCH")}, {}, {},
                              &catalogue, nullptr, {}, nullptr, &service);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *sourceCombo = dialog.findChild<QComboBox *>(QStringLiteral("bookmarkImportSource"));
  auto *deleteSourceBtn =
      dialog.findChild<QPushButton *>(QStringLiteral("bookmarkImportDeleteSource"));
  QVERIFY(list);
  QVERIFY(sourceCombo);
  QVERIFY(deleteSourceBtn);
  QCOMPARE(list->count(), 40);
  QTRY_VERIFY_WITH_TIMEOUT(list->verticalScrollBar()->maximum() > 0, 3000);

  const int targetRow = 24;
  list->setCurrentRow(targetRow);
  list->scrollToItem(list->item(targetRow), QAbstractItemView::PositionAtCenter);
  QApplication::processEvents();
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("tt9100015"));
  QCOMPARE(sourceCombo->count(), 2);
  const int scrollBeforeDelete = list->verticalScrollBar()->value();
  QVERIFY(scrollBeforeDelete > 0);
  QCOMPARE(scrollBeforeDelete, list->verticalScrollBar()->maximum());

  deleteSourceBtn->click();
  QApplication::processEvents();

  QCOMPARE(list->count(), 40);
  QCOMPARE(list->currentRow(), targetRow);
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("tt9100015"));
  QCOMPARE(sourceCombo->count(), 1);
  // The saved scroll edge is the bottom of the list; after the repopulate the
  // viewport stays anchored there and the selected candidate remains visible.
  QCOMPARE(list->verticalScrollBar()->value(), list->verticalScrollBar()->maximum());
  QVERIFY(list->verticalScrollBar()->value() > 0);
  const QRect selectedRect = list->visualItemRect(list->currentItem());
  QVERIFY(list->viewport()->rect().contains(selectedRect.center()));

  bridge->abort();
}

void BookmarksTest::sortsStablyAndFiltersLargeCollections() {
  QList<BookmarkEntry> entries{
      makeBookmark("first equal-date", "https://first.invalid", "", 10000),
      makeBookmark("second equal-date", "https://second.invalid", "", 10000),
  };
  for (int index = 0; index < 399; ++index) {
    entries.append(makeBookmark(QStringLiteral("Bookmark %1").arg(index),
                                QStringLiteral("https://example.invalid/%1").arg(index),
                                QStringLiteral("Imported"), 9999 - index));
  }

  BookmarkModel model;
  installModelTester(&model);
  model.setEntries(std::move(entries));
  QCOMPARE(model.rowCount(), 401);
  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           QStringLiteral("first equal-date"));
  QCOMPARE(model.data(model.index(1, 0), BookmarkModel::UrlRole).toString(),
           QStringLiteral("https://second.invalid"));

  QVERIFY(model.data(model.index(400, 0), BookmarkModel::FolderRole).isValid());
}

void BookmarksTest::extractsCandidatesFromBookmarksMatchingConfiguredFolders() {
  QList<BookmarkEntry> entries = {
      makeBookmark("Example Series A (TV Series) - IMDb: Resume after season one",
                   "https://www.imdb.com/title/tt7000001/",
                   "Bookmarks bar / TODO_WATCH", 1),
      makeBookmark("Non-IMDb Link", "https://animesite.invalid/watch/naruto",
                   "Bookmarks bar / anime", 2),
      makeBookmark("Steins Gate", "https://m.imdb.com/title/tt1910272/?ref_=nv_sr_srsg_0",
                   "Bookmarks bar / anime", 3),
      makeBookmark("Already Tracked", "https://imdb.com/title/tt0994314/", "Bookmarks bar / anime",
                   4),
      makeBookmark("Ignored Folder IMDb", "https://imdb.com/title/tt1234567/",
                   "Bookmarks bar / Work", 5)};

  QSet<QString> existingIds = {"tt0994314"};
  QStringList scanFolders = {"TODO_WATCH", "anime"};

  auto candidates = bookmarkCandidatesFromEntries(entries, scanFolders, existingIds);

  QCOMPARE(candidates.size(), 2);
  QCOMPARE(candidates[0].id, QStringLiteral("tt7000001"));
  QCOMPARE(candidates[1].id, QStringLiteral("tt1910272"));
  QCOMPARE(candidates[0].title, QStringLiteral("Example Series A"));
  QCOMPARE(candidates[0].notes, QStringLiteral("Resume after season one"));
  QCOMPARE(candidates[0].originalIndex, 0);
  QCOMPARE(candidates[1].originalIndex, 1);
  QVERIFY(candidates[0].tags.isEmpty());
  QCOMPARE(candidates[1].tags, QStringList{QStringLiteral("ANIME")});
}

void BookmarksTest::animeFolderTagWinsOverProviderGenres() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt1234567"));

  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  const QJsonObject bookmark = {
      {"type", "folder"},
      {"name", "My Anime"},
      {"children", QJsonArray{QJsonObject{{"type", "url"},
                                          {"name", "Some Show"},
                                          {"url", "https://www.imdb.com/title/tt1234567/"}}}}};
  const QJsonObject root = {{"roots", QJsonObject{{"bookmark_bar", bookmark}}}};
  QFile bookmarksFile(bookmarksPath);
  QVERIFY(bookmarksFile.open(QIODevice::WriteOnly));
  bookmarksFile.write(QJsonDocument(root).toJson());
  bookmarksFile.close();

  // The tag is on the candidate before any preview arrives, so the import always
  // carries it.
  const QList<BookmarkEntry> entries = CommonUi::ChromiumBookmarks::load(bookmarksPath);
  const auto candidates =
      bookmarkCandidatesFromEntries(entries, {QStringLiteral("anime")}, {});
  QCOMPARE(candidates.size(), 1);
  QCOMPARE(candidates.first().tags, QStringList{QStringLiteral("ANIME")});
}

void BookmarksTest::bookmarkImportMergesProviderGenresWithFolderTag() {
  WatchlistCacheFileGuard cacheGuard;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Some Show", "tt1234570"}}));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/metadata/preview")) {
      return jsonResponse(
          R"json({"synopsis":"Fixture synopsis","genres":["Drama","anime"]})json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {QStringLiteral("anime")}, {}, {}, &catalogue, nullptr,
                              {}, &client);
  auto *tags = dialog.findChild<CommonUi::TagChipEditor *>();
  QVERIFY(tags);
  QCOMPARE(tags->tags(), QStringList{QStringLiteral("ANIME")});

  const QStringList mergedTags{QStringLiteral("ANIME"), QStringLiteral("DRAMA")};
  QTRY_COMPARE_WITH_TIMEOUT(tags->tags(), mergedTags, 3000);
  QVERIFY(!server.receivedRequests.isEmpty());
  QVERIFY(server.receivedRequests.first().path.startsWith("/api/metadata/preview"));

  QStringList importedTags;
  connect(&dialog, &BookmarkImportDialog::importShow, &dialog,
          [&importedTags](const QString &, const QString &, std::optional<quint32>, bool, bool,
                          const QString &, const QStringList &candidateTags, bool) {
            importedTags = candidateTags;
          });
  dialog.show();
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(importButton);
  importButton->click();
  QCOMPARE(importedTags, mergedTags);
}

void BookmarksTest::bookmarkImportControllerOwnsDraftsIgnoredAndNoClientFlow() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath(QStringLiteral("bookmarks.json"));
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{QStringLiteral("Alpha"), QStringLiteral("tt9300001"), 100},
                                              {QStringLiteral("Bravo"), QStringLiteral("tt9300002"), 200},
                                              {QStringLiteral("Charlie"), QStringLiteral("tt9300003"), 300}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportController controller(bookmarksPath, {QStringLiteral("anime")}, {}, {}, &catalogue,
                                      nullptr, nullptr);
  QCOMPARE(controller.candidateCount(), 3);
  QCOMPARE(controller.candidateAt(0)->id, QStringLiteral("tt9300003"));
  QCOMPARE(controller.candidateAt(2)->id, QStringLiteral("tt9300001"));

  controller.setCandidateTitle(0, QStringLiteral("Edited"));
  controller.setCandidateNotes(0, QStringLiteral("typed note"));
  controller.setCandidateTags(0, {QStringLiteral("TAG")});
  QSignalSpy ignoredSpy(&controller, &BookmarkImportController::ignoredIdsChanged);
  controller.toggleIgnored(QStringLiteral("tt9300003"));
  QCOMPARE(ignoredSpy.count(), 1);
  QVERIFY(controller.ignoredIds().contains(QStringLiteral("tt9300003")));
  const BookmarkCandidate *moved = controller.candidateById(QStringLiteral("tt9300003"));
  QVERIFY(moved);
  QVERIFY(moved->ignored);
  QCOMPARE(controller.candidateAt(2)->id, QStringLiteral("tt9300003"));
  QCOMPARE(moved->title, QStringLiteral("Edited"));
  QCOMPARE(moved->notes, QStringLiteral("typed note"));
  QCOMPARE(moved->tags, QStringList{QStringLiteral("TAG")});

  QSignalSpy synopsisSpy(&controller, &BookmarkImportController::synopsisReady);
  controller.fetchCandidatePreview(QStringLiteral("tt9300001"), false);
  QCOMPARE(synopsisSpy.count(), 1);
  QCOMPARE(controller.cachedSynopsis(QStringLiteral("tt9300001")),
           QStringLiteral("No synopsis available."));
  QVERIFY(controller.hasCachedSynopsis(QStringLiteral("tt9300001")));
  controller.fetchCandidatePreview(QStringLiteral("tt9300001"), false);
  QCOMPARE(synopsisSpy.count(), 2);

  QSignalSpy importSpy(&controller, &BookmarkImportController::importShow);
  QSignalSpy completedSpy(&controller, &BookmarkImportController::importCompleted);
  BookmarkImportRequest request;
  request.id = QStringLiteral("tt9300003");
  request.title = QStringLiteral("Edited");
  request.notes = QStringLiteral("typed note");
  request.tags = {QStringLiteral("TAG")};
  request.isIgnored = false;
  controller.startImport(request);
  QCOMPARE(importSpy.count(), 1);
  QCOMPARE(importSpy.first().at(0).toString(), QStringLiteral("tt9300003"));
  QCOMPARE(importSpy.first().at(5).toString(), QStringLiteral("typed note"));
  QCOMPARE(importSpy.first().at(6).toStringList(), QStringList{QStringLiteral("TAG")});
  QCOMPARE(completedSpy.count(), 1);
  QVERIFY(!controller.ignoredIds().contains(QStringLiteral("tt9300003")));
  QCOMPARE(controller.candidateCount(), 2);
  QVERIFY(!controller.candidateById(QStringLiteral("tt9300003")));
  QVERIFY(!controller.removeCandidate(QStringLiteral("tt9300003")));
}

void BookmarksTest::bookmarkImportTitlesAreEditableAndImportedWithoutIds() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt1234567"));

  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  const QJsonObject bookmark = {
      {"type", "folder"},
      {"name", "anime"},
      {"children", QJsonArray{QJsonObject{{"type", "url"},
                                          {"name", "Original bookmark title"},
                                          {"url", "https://www.imdb.com/title/tt1234567/"}}}}};
  const QJsonObject root = {{"roots", QJsonObject{{"bookmark_bar", bookmark}}}};
  QFile bookmarksFile(bookmarksPath);
  QVERIFY(bookmarksFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  bookmarksFile.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
  bookmarksFile.close();

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(list->count(), 1);
  QListWidgetItem *item = list->item(0);
  QCOMPARE(item->text(), QStringLiteral("Original bookmark title"));
  QCOMPARE(item->data(Qt::UserRole).toString(), QStringLiteral("tt1234567"));
  QVERIFY(item->flags().testFlag(Qt::ItemIsEditable));
  dialog.show();
  QApplication::processEvents();

  list->editItem(item);
  QApplication::processEvents();
  QLineEdit *itemEditor = list->findChild<QLineEdit *>();
  QVERIFY(itemEditor);
  itemEditor->setText("Edited bookmark title");
  QTest::keyClick(itemEditor, Qt::Key_Return);
  QApplication::processEvents();
  QCOMPARE(item->text(), QStringLiteral("Edited bookmark title"));

  QLineEdit *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  QVERIFY(titleEdit);
  titleEdit->setText("Transient import title");
  QCOMPARE(item->text(), QStringLiteral("Transient import title"));

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);
  QPushButton *targetImportButton = findImportButton(dialog);
  QVERIFY(targetImportButton);
  targetImportButton->click();
  QCOMPARE(imported.size(), 1);
  QCOMPARE(imported.first().title, QStringLiteral("Transient import title"));

  QVERIFY(bookmarksFile.open(QIODevice::ReadOnly));
  const QJsonDocument savedBookmarks = QJsonDocument::fromJson(bookmarksFile.readAll());
  bookmarksFile.close();
  QCOMPARE(savedBookmarks.object()
               .value("roots")
               .toObject()
               .value("bookmark_bar")
               .toObject()
               .value("children")
               .toArray()
               .first()
               .toObject()
               .value("name")
               .toString(),
           QStringLiteral("Original bookmark title"));
}

void BookmarksTest::bookmarkImportPressingEnterImportsCandidate() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt7654321"));
  QVERIFY(seedPosterCache("tt7654322"));

  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath,
                              {{"Enter test title 1", "tt7654321"},
                               {"Enter test title 2", "tt7654322"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();
  QCOMPARE(dialog.candidateCount(), 2);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QVERIFY(notesInput);
  notesInput->setPlainText("Important note");
  QTest::keyClick(notesInput, Qt::Key_Return);
  QApplication::processEvents();

  QCOMPARE(imported.size(), 1);
  QCOMPARE(imported.last().title, QStringLiteral("Enter test title 1"));
  QCOMPARE(imported.last().notes, QStringLiteral("Important note"));
  QCOMPARE(notesInput->toPlainText(), QString());
  QCOMPARE(dialog.candidateCount(), 1);
  QVERIFY(dialog.isVisible());

  QTest::keyClick(notesInput, Qt::Key_Return);
  QApplication::processEvents();
  QCOMPARE(imported.size(), 2);
  QCOMPARE(imported.last().title, QStringLiteral("Enter test title 2"));
  QCOMPARE(imported.last().notes, QString());
  QCOMPARE(dialog.candidateCount(), 0);
}

void BookmarksTest::bookmarkImportDoesNotDuplicateNeighbourTitlesAfterImport() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"},
                                              {"Bravo", "tt8800002"},
                                              {"Charlie", "tt8800003"},
                                              {"Delta", "tt8800004"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(list);
  QVERIFY(titleEdit);
  QVERIFY(importButton);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  QCOMPARE(listTexts(list), QStringList({"Alpha", "Bravo", "Charlie", "Delta"}));

  list->setCurrentRow(0);
  QApplication::processEvents();
  importButton->click();
  QApplication::processEvents();
  QCOMPARE(listTexts(list), QStringList({"Bravo", "Charlie", "Delta"}));
  QCOMPARE(listIds(list), QStringList({"tt8800002", "tt8800003", "tt8800004"}));
  QCOMPARE(dialog.candidateCount(), 3);
  QCOMPARE(list->currentRow(), 0);
  QCOMPARE(titleEdit->text(), QStringLiteral("Bravo"));

  list->setCurrentRow(1);
  QApplication::processEvents();
  QCOMPARE(titleEdit->text(), QStringLiteral("Charlie"));
  importButton->click();
  QApplication::processEvents();
  QCOMPARE(listTexts(list), QStringList({"Bravo", "Delta"}));
  QCOMPARE(listIds(list), QStringList({"tt8800002", "tt8800004"}));
  QCOMPARE(dialog.candidateCount(), 2);
  QCOMPARE(list->currentRow(), 1);
  QCOMPARE(titleEdit->text(), QStringLiteral("Delta"));

  importButton->click();
  QApplication::processEvents();
  QCOMPARE(listTexts(list), QStringList({"Bravo"}));
  QCOMPARE(listIds(list), QStringList({"tt8800002"}));
  QCOMPARE(dialog.candidateCount(), 1);
  QCOMPARE(list->currentRow(), 0);
  QCOMPARE(titleEdit->text(), QStringLiteral("Bravo"));

  QStringList importedIds;
  for (const ImportedShow &entry : imported) {
    importedIds.append(entry.id);
  }
  QCOMPARE(importedIds, QStringList({"tt8800001", "tt8800003", "tt8800004"}));
}

void BookmarksTest::bookmarkImportKeepsListAndDetailsConsistentWhileImportingAll() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(
      bookmarksPath, {{"One", "tt8810001"}, {"Two", "tt8810002"}, {"Three", "tt8810003"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(list && titleEdit && importButton);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  const QStringList expectedOrder = {"One", "Two", "Three"};
  for (int step = 0; step < expectedOrder.size(); ++step) {
    QCOMPARE(list->count(), expectedOrder.size() - step);
    QCOMPARE(dialog.candidateCount(), list->count());
    QCOMPARE(titleEdit->text(), expectedOrder.at(step));
    QCOMPARE(listTexts(list), expectedOrder.mid(step));
    importButton->click();
    QApplication::processEvents();
  }

  QStringList importedTitles;
  for (const ImportedShow &entry : imported) {
    importedTitles.append(entry.title);
  }
  QCOMPARE(importedTitles, expectedOrder);
  QCOMPARE(list->count(), 0);
  QCOMPARE(dialog.candidateCount(), 0);
  QVERIFY(titleEdit->text().isEmpty());
  QVERIFY(!importButton->isEnabled());
}

void BookmarksTest::bookmarkImportClearsNotesAfterImport() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(
      writeAnimeBookmarks(bookmarksPath, {{"Notes One", "tt8820001"}, {"Notes Two", "tt8820002"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(importButton);

  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QVERIFY(notesInput);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  notesInput->setPlainText("Only for the first one");
  importButton->click();
  QApplication::processEvents();

  QVERIFY(notesInput->toPlainText().isEmpty());
  QCOMPARE(dialog.candidateCount(), 1);

  importButton->click();
  QApplication::processEvents();
  QVERIFY(notesInput->toPlainText().isEmpty());
  QCOMPARE(imported.size(), 2);
  QCOMPARE(imported.at(0).notes, QStringLiteral("Only for the first one"));
  QCOMPARE(imported.at(1).notes, QString());
  QCOMPARE(dialog.candidateCount(), 0);
}

void BookmarksTest::bookmarkImportSplitsTvSeriesTitleAndPopulatesNotes() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(
      bookmarksPath, {{"Let This Grieving Soul Retire! (TV Series 2024– ) - IMDb - similar "
                       "humor example series g",
                       "tt32508529"},
                      {"Let This Grieving Soul Retire!- similar humor example series g", "tt32508530"},
                      {"Welcome to Demon-School, Iruma-kun (TV Series 2019–2026) - IMDb "
                       "blahblah",
                       "tt10086884"},
                      {"Example Series A (TV Series 2022– ) - IMDb", "tt7000001"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(list && titleEdit && notesInput && importButton);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  struct ExpectedStep {
    QString title;
    QString notes;
  };
  const QList<ExpectedStep> steps = {
      {QStringLiteral("Let This Grieving Soul Retire!"), QStringLiteral("- similar humor example series g")},
      {QStringLiteral("Let This Grieving Soul Retire!"), QStringLiteral("- similar humor example series g")},
      {QStringLiteral("Welcome to Demon-School, Iruma-kun"), QStringLiteral("blahblah")},
      {QStringLiteral("Example Series A"), QString()}};

  for (const auto &step : steps) {
    QCOMPARE(list->item(0)->text(), step.title);
    QCOMPARE(titleEdit->text(), step.title);
    QCOMPARE(notesInput->toPlainText(), step.notes);
    importButton->click();
    QApplication::processEvents();
    QCOMPARE(imported.last().title, step.title);
    QCOMPARE(imported.last().notes, step.notes);
  }
}

void BookmarksTest::bookmarkImportIgnoredItemsMarkedAndSortedToBottom() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"},
                                              {"Bravo", "tt8800002"},
                                              {"Charlie", "tt8800003"},
                                              {"Delta", "tt8800004"}}));

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue, nullptr,
                              {"tt8800002"});
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(dialog.candidateCount(), 4);

  QCOMPARE(listTexts(list), QStringList({"Alpha", "Charlie", "Delta", "Bravo"}));
  QCOMPARE(listIds(list), QStringList({"tt8800001", "tt8800003", "tt8800004", "tt8800002"}));

  QVERIFY(!dialog.isCandidateIgnored("tt8800001"));
  QVERIFY(dialog.isCandidateIgnored("tt8800002"));
  QVERIFY(!dialog.isCandidateIgnored("tt8800003"));
  QVERIFY(!dialog.isCandidateIgnored("tt8800004"));
}

void BookmarksTest::bookmarkImportRightClickTogglesIgnoreAndPersists() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"},
                                              {"Bravo", "tt8800002"},
                                              {"Charlie", "tt8800003"},
                                              {"Delta", "tt8800004"}}));

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue, nullptr,
                              {"tt8800002"});
  QSet<QString> savedIgnored{"tt8800002"};
  connect(&dialog, &BookmarkImportDialog::ignoredIdsChanged, &dialog,
          [&savedIgnored](const QSet<QString> &ids) { savedIgnored = ids; });
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);

  QScopedPointer<QMenu> menuAlpha(dialog.createContextMenu(0));
  QVERIFY(menuAlpha);
  QCOMPARE(menuAlpha->actions().last()->text(), QStringLiteral("Ignore"));

  QScopedPointer<QMenu> menuBravo(dialog.createContextMenu(3));
  QVERIFY(menuBravo);
  QCOMPARE(menuBravo->actions().last()->text(), QStringLiteral("Unignore"));

  dialog.toggleIgnoreCandidate("tt8800003");
  QApplication::processEvents();

  QCOMPARE(listTexts(list), QStringList({"Alpha", "Delta", "Bravo", "Charlie"}));
  QCOMPARE(listIds(list), QStringList({"tt8800001", "tt8800004", "tt8800002", "tt8800003"}));

  QVERIFY(savedIgnored.contains("tt8800002"));
  QVERIFY(savedIgnored.contains("tt8800003"));

  dialog.toggleIgnoreCandidate("tt8800002");
  QApplication::processEvents();

  QCOMPARE(listTexts(list), QStringList({"Alpha", "Bravo", "Delta", "Charlie"}));
  QCOMPARE(listIds(list), QStringList({"tt8800001", "tt8800002", "tt8800004", "tt8800003"}));

  QVERIFY(!savedIgnored.contains("tt8800002"));
  QVERIFY(savedIgnored.contains("tt8800003"));
}

void BookmarksTest::bookmarkImportIgnoredItemsCanBeImportedNormally() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"}, {"Bravo", "tt8800002"}}));

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue, nullptr,
                              {"tt8800002"});
  QSet<QString> savedIgnored{"tt8800002"};
  connect(&dialog, &BookmarkImportDialog::ignoredIdsChanged, &dialog,
          [&savedIgnored](const QSet<QString> &ids) { savedIgnored = ids; });
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QCheckBox *ignoreCheck = nullptr;
  for (QCheckBox *check : dialog.findChildren<QCheckBox *>()) {
    if (check->text() == QStringLiteral("Ignore")) {
      ignoreCheck = check;
      break;
    }
  }
  QPushButton *importButton = findImportButton(dialog);

  QVERIFY(list);
  QVERIFY(titleEdit);
  QVERIFY(notesInput);
  QVERIFY(ignoreCheck);
  QVERIFY(importButton);

  QList<ImportedShow> imported;
  connectImportSpy(dialog, imported);

  list->setCurrentRow(1);
  QApplication::processEvents();
  QCOMPARE(titleEdit->text(), QStringLiteral("Bravo"));
  ignoreCheck->setChecked(false);

  notesInput->setPlainText("Note on ignored item");
  importButton->click();
  QApplication::processEvents();

  QCOMPARE(imported.size(), 1);
  QCOMPARE(imported.first().id, QStringLiteral("tt8800002"));
  QCOMPARE(imported.first().title, QStringLiteral("Bravo"));
  QCOMPARE(imported.first().notes, QStringLiteral("Note on ignored item"));
  QCOMPARE(dialog.candidateCount(), 1);
  QCOMPARE(listTexts(list), QStringList({"Alpha"}));

  QVERIFY(!savedIgnored.contains("tt8800002"));
}

void BookmarksTest::bookmarkImportKeyboardNavigationUpDownAndTabRight() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"}, {"Charlie", "tt8800003"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  auto *titleEdit = dialog.findChild<QLineEdit *>("bookmarkImportTitle");
  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QVERIFY(list);
  QVERIFY(titleEdit);
  QVERIFY(notesInput);

  list->setFocus();
  list->setCurrentRow(0);
  QApplication::processEvents();
  QCOMPARE(list->currentRow(), 0);
  QVERIFY(list->hasFocus());

  QTest::keyClick(list, Qt::Key_Right);
  QApplication::processEvents();
  QVERIFY(titleEdit->hasFocus());

  QTest::keyClick(titleEdit, Qt::Key_Down);
  QApplication::processEvents();
  QVERIFY(notesInput->hasFocus());

  QTest::keyClick(notesInput, Qt::Key_Up);
  QApplication::processEvents();
  QVERIFY(titleEdit->hasFocus());

  QTest::keyClick(titleEdit, Qt::Key_Up);
  QApplication::processEvents();
  QVERIFY(list->hasFocus());

  QTest::keyClick(list, Qt::Key_Tab);
  QApplication::processEvents();
  QVERIFY(titleEdit->hasFocus());
}

void BookmarksTest::bookmarkImportExcludesTitlesAlreadyInWatchlistFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800001"}, {"Bravo", "tt8800002"}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {"tt8800002"}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(dialog.candidateCount(), 1);
  QCOMPARE(listTexts(list), QStringList({"Alpha"}));
  QCOMPARE(listIds(list), QStringList({"tt8800001"}));
}

void BookmarksTest::bookmarkImportSortsLatestAddedFirst() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");

  QVERIFY(writeAnimeBookmarks(bookmarksPath,
                              {{"Old MediaItem", "tt1000001", 13434600000000000LL},
                               {"Newest MediaItem", "tt1000002", 13435800000000000LL},
                               {"Middle MediaItem", "tt1000003", 13435000000000000LL}}));

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue);
  dialog.show();
  QApplication::processEvents();

  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(listTexts(list), QStringList({"Newest MediaItem", "Middle MediaItem", "Old MediaItem"}));
  QCOMPARE(listIds(list), QStringList({"tt1000002", "tt1000003", "tt1000001"}));
}

// A create the daemon refuses must leave the bookmark and its typed notes where
// they were; only an acknowledged create removes the row.
void BookmarksTest::bookmarkImportKeepsCandidateAndNotesUntilTheDaemonConfirms() {
  WatchlistCacheFileGuard cacheGuard;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString bookmarksPath = tempDir.filePath("bookmarks.json");
  QVERIFY(writeAnimeBookmarks(bookmarksPath, {{"Alpha", "tt8800010"}}));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool refuse = true;
  server.responseHandler = [&refuse](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "POST" && req.path == "/api/items") {
      return refuse ? httpResponse(422, "Unprocessable Entity", R"json({"error":"refused"})json",
                                   "Content-Type: application/json\r\n")
                    : jsonResponse("{}");
    }
    return jsonResponse("[]");
  };

  Config config = configWithWatchlistDir(tempDir.filePath("mymedia"));
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  BookmarkImportDialog dialog(bookmarksPath, {"anime"}, {}, {}, &catalogue, nullptr, {},
                              &client);
  QObject::connect(
      &dialog, &BookmarkImportDialog::importShow, &dialog,
      [&client](const QString &id, const QString &title, std::optional<quint32> season,
                bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                bool isIgnored) {
        client.addShow(id, title, season, isMovie, watched, notes, tags, false, isIgnored);
      });
  QSignalSpy completed(&client, &WatchlistClient::itemAddCompleted);

  // The refusal is reported in a modal dialog; acknowledge it so the test can
  // keep driving the import flow whether the error is a message box or a
  // CommonUI dialog.
  QTimer acceptDialogs;
  QObject::connect(&acceptDialogs, &QTimer::timeout, &dialog, []() {
    if (auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
      modal->accept();
    }
  });
  acceptDialogs.start(5);

  dialog.show();
  QApplication::processEvents();
  auto *list = dialog.findChild<QListWidget *>();
  auto *notesInput = dialog.findChild<QPlainTextEdit *>("bookmarkImportNotes");
  QPushButton *importButton = findImportButton(dialog);
  QVERIFY(list);
  QVERIFY(notesInput);
  QVERIFY(importButton);
  QCOMPARE(list->count(), 1);

  list->setCurrentRow(0);
  QApplication::processEvents();
  notesInput->setPlainText(QStringLiteral("typed note"));
  importButton->click();

  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
  QVERIFY(!completed.first().at(1).toBool());
  QVERIFY(!completed.first().at(2).toBool());
  QCOMPARE(dialog.candidateCount(), 1);
  QCOMPARE(list->count(), 1);
  QCOMPARE(notesInput->toPlainText(), QStringLiteral("typed note"));

  refuse = false;
  importButton->click();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 2, 3000);
  QVERIFY(completed.at(1).at(1).toBool());
  QTRY_COMPARE_WITH_TIMEOUT(dialog.candidateCount(), 0, 3000);
  QCOMPARE(notesInput->toPlainText(), QString());
  acceptDialogs.stop();
}

QTEST_MAIN(BookmarksTest)
#include "bookmarks_test.moc"
