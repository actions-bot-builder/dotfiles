// The cache is a thin layer over a store: a fixture with a mock store pins the
// reads and writes it performs, and a temp-dir fixture covers the real file
// path it falls back to. Both are GoogleTest fixtures so a failure in one case
// leaves the other untouched.

#include "core/watchlistcache.h"

#include <common-qt/gtest_printers.h>
#include <common-qt/prelude.h>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

namespace {

using testing::_;
using testing::Eq;
using testing::Return;
using testing::SizeIs;

class MockStore : public WatchlistCache::Store {
public:
  MOCK_METHOD(QByteArray, read, (const QString &path), (const, override));
  MOCK_METHOD(bool, write, (const QString &path, const QByteArray &data), (const, override));
};

MediaItem makeShow(const QString &id, const QString &title) {
  MediaItem show;
  show.id = id;
  show.type = QStringLiteral("tv");
  show.title = title;
  return show;
}

/// One file in a temp dir for the cases that go through the real store.
class CacheFileTest : public testing::Test {
protected:
  void SetUp() override { ASSERT_TRUE(m_dir.isValid()); }

  QString path(const QString &name = QStringLiteral("cache.json")) const {
    return m_dir.filePath(name);
  }

  QString writeFile(const QString &name, const QByteArray &contents) {
    QFile file(m_dir.filePath(name));
    if (!file.open(QIODevice::WriteOnly)) {
      ADD_FAILURE() << "cannot write " << m_dir.filePath(name).toStdString();
      return file.fileName();
    }
    file.write(contents);
    return file.fileName();
  }

private:
  QTemporaryDir m_dir;
};

TEST_F(CacheFileTest, RoundTripKeepsItemsAndTheirLocalPath) {
  MediaItem show = makeShow(QStringLiteral("tt_round_trip"), QStringLiteral("Round Trip"));
  show.localPath = QStringLiteral("/media/Round Trip");
  ASSERT_TRUE(WatchlistCache::save({show}, path()));

  const QList<MediaItem> restored = WatchlistCache::load(path());
  ASSERT_THAT(restored, SizeIs(1));
  EXPECT_THAT(restored.front().id, Eq(show.id));
  EXPECT_THAT(restored.front().title, Eq(show.title));
  EXPECT_THAT(restored.front().localPath, Eq(show.localPath));
}

TEST_F(CacheFileTest, PendingCustomOrderRoundTripsAndClears) {
  const QString orderPath = path(QStringLiteral("pending_order.json"));
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(orderPath).has_value());

  WatchlistCache::PendingCustomOrder pending;
  pending.order = {QStringLiteral("tt_second"), QStringLiteral("tt_first")};
  pending.destination = QStringLiteral("http://server-one/api");
  pending.generation = 7;
  ASSERT_TRUE(WatchlistCache::savePendingCustomOrder(pending, orderPath));
  const auto restored = WatchlistCache::loadPendingCustomOrder(orderPath);
  ASSERT_TRUE(restored.has_value());
  EXPECT_THAT(restored->order, Eq(pending.order));
  EXPECT_THAT(restored->destination, Eq(pending.destination));
  EXPECT_THAT(restored->generation, Eq(pending.generation));

  ASSERT_TRUE(WatchlistCache::clearPendingCustomOrder(orderPath));
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(orderPath).has_value());
}

TEST_F(CacheFileTest, PendingItemEditsRoundTripInQueueOrder) {
  const QString editsPath = path(QStringLiteral("pending_edits.json"));
  QList<WatchlistCache::PendingItemEdit> edits{
      {QStringLiteral("operation-one"), QStringLiteral("tt_first"),
       QStringLiteral("http://library-one/api"),
       {{QStringLiteral("notes"), QStringLiteral("first note")}}},
      {QStringLiteral("operation-two"), QStringLiteral("tt_first"),
       QStringLiteral("http://library-one/api"),
       {{QStringLiteral("notes"), QStringLiteral("newer note")}}},
  };

  ASSERT_TRUE(WatchlistCache::savePendingItemEdits(edits, editsPath));
  const WatchlistCache::PendingItemEditsLoad restored =
      WatchlistCache::loadPendingItemEdits(editsPath);
  ASSERT_TRUE(restored.valid);
  EXPECT_THAT(restored.operations, Eq(edits));
}

/// The entry's kind is what decides which request a replay sends, so it has to
/// survive a restart with the payload it was queued with.
TEST_F(CacheFileTest, PendingItemOpsRoundTripAndVersionOneEntryIsAPatch) {
  const QString editsPath = path(QStringLiteral("pending_ops.json"));
  const QList<WatchlistCache::PendingItemEdit> edits{
      {QStringLiteral("op-create"), QStringLiteral("tt_new"), QStringLiteral("http://library/api"),
       {{QStringLiteral("id"), QStringLiteral("tt_new")}, {QStringLiteral("notes"), QStringLiteral("kept")}},
       WatchlistCache::PendingItemOp::Create},
      {QStringLiteral("op-delete"), QStringLiteral("tt_gone"), QStringLiteral("http://library/api"),
       {{QStringLiteral("is_deleted"), true}}, WatchlistCache::PendingItemOp::Delete},
  };

  ASSERT_TRUE(WatchlistCache::savePendingItemEdits(edits, editsPath));
  const WatchlistCache::PendingItemEditsLoad restored =
      WatchlistCache::loadPendingItemEdits(editsPath);
  ASSERT_TRUE(restored.valid);
  EXPECT_THAT(restored.operations, Eq(edits));

  // Version 1 wrote patches only and had no op key at all.
  const QString versionOnePath = writeFile(
      QStringLiteral("version_one_ops.json"),
      R"json({"version":1,"operations":[{"operation_id":"operation-one",
      "item_id":"tt_one","destination":"http://library/api",
      "fields":{"notes":"kept"}}]})json");
  const WatchlistCache::PendingItemEditsLoad versionOne =
      WatchlistCache::loadPendingItemEdits(versionOnePath);
  ASSERT_TRUE(versionOne.valid);
  ASSERT_THAT(versionOne.operations, SizeIs(1));
  EXPECT_EQ(versionOne.operations.front().op, WatchlistCache::PendingItemOp::Patch);

  // An unknown kind cannot be replayed as something else, so the file is kept
  // and the client refuses to send any of it.
  const QString unknownOpPath = writeFile(
      QStringLiteral("unknown_op.json"),
      R"json({"version":2,"operations":[{"operation_id":"operation-one",
      "item_id":"tt_one","destination":"http://library/api",
      "fields":{"notes":"kept"},"op":"future_op"}]})json");
  EXPECT_FALSE(WatchlistCache::loadPendingItemEdits(unknownOpPath).valid);
}

TEST_F(CacheFileTest, LegacyPendingItemEditsAreRejectedWithoutRewrite) {
  const QByteArray legacyBytes =
      R"json({"edits":{"TT_LEGACY":{"notes":"kept note","tags":["one","two"]}}})json";
  const QString editsPath = writeFile(
      QStringLiteral("legacy_pending_edits.json"), legacyBytes);

  const WatchlistCache::PendingItemEditsLoad legacy =
      WatchlistCache::loadPendingItemEdits(editsPath);
  EXPECT_FALSE(legacy.valid);
  EXPECT_TRUE(legacy.operations.isEmpty());
  QFile unchanged(editsPath);
  ASSERT_TRUE(unchanged.open(QIODevice::ReadOnly));
  EXPECT_THAT(unchanged.readAll(), Eq(legacyBytes));
}

TEST_F(CacheFileTest, EmptyExistingPendingEditFileIsPreservedAsInvalid) {
  const QString editsPath = writeFile(QStringLiteral("empty_pending_edits.json"), {});

  const WatchlistCache::PendingItemEditsLoad loaded =
      WatchlistCache::loadPendingItemEdits(editsPath);
  EXPECT_FALSE(loaded.valid);
  EXPECT_TRUE(loaded.operations.isEmpty());
}

TEST_F(CacheFileTest, UnknownOutboxKeysAreRejectedWithoutConstrainingPatchFields) {
  const QByteArray unknownEnvelope =
      R"json({"version":1,"operations":[],"future_envelope_key":true})json";
  const QString envelopePath = writeFile(QStringLiteral("unknown_envelope.json"), unknownEnvelope);
  EXPECT_FALSE(WatchlistCache::loadPendingItemEdits(envelopePath).valid);
  QFile unchangedEnvelope(envelopePath);
  ASSERT_TRUE(unchangedEnvelope.open(QIODevice::ReadOnly));
  EXPECT_THAT(unchangedEnvelope.readAll(), Eq(unknownEnvelope));

  const QByteArray unknownOperation = R"json({"version":1,"operations":[{
      "operation_id":"operation-one","item_id":"tt_one",
      "destination":"http://library-one/api","fields":{"notes":"keep"},
      "future_operation_key":"keep me"}]})json";
  const QString operationPath = writeFile(QStringLiteral("unknown_operation.json"),
                                           unknownOperation);
  EXPECT_FALSE(WatchlistCache::loadPendingItemEdits(operationPath).valid);
  QFile unchangedOperation(operationPath);
  ASSERT_TRUE(unchangedOperation.open(QIODevice::ReadOnly));
  EXPECT_THAT(unchangedOperation.readAll(), Eq(unknownOperation));

  const QString missingDestinationPath = writeFile(
      QStringLiteral("missing_destination.json"),
      R"json({"version":1,"operations":[{"operation_id":"operation-one",
      "item_id":"tt_one","fields":{"notes":"keep"}}]})json");
  EXPECT_FALSE(WatchlistCache::loadPendingItemEdits(missingDestinationPath).valid);

  const QString emptyDestinationPath = writeFile(
      QStringLiteral("empty_destination.json"),
      R"json({"version":1,"operations":[{"operation_id":"operation-one",
      "item_id":"tt_one","destination":"  ","fields":{"notes":"keep"}}]})json");
  EXPECT_FALSE(WatchlistCache::loadPendingItemEdits(emptyDestinationPath).valid);

  const QString futureFieldPath = writeFile(
      QStringLiteral("future_patch_field.json"),
      R"json({"version":1,"operations":[{"operation_id":"operation-one",
      "item_id":"tt_one","destination":"http://library-one/api",
      "fields":{"future_patch_field":{"nested":true}}}]})json");
  const WatchlistCache::PendingItemEditsLoad futureField =
      WatchlistCache::loadPendingItemEdits(futureFieldPath);
  ASSERT_TRUE(futureField.valid);
  ASSERT_THAT(futureField.operations, SizeIs(1));
  EXPECT_TRUE(futureField.operations.front().fields.contains(QStringLiteral("future_patch_field")));
}

/// A row that is not a string cannot be dropped silently: the rest of the list
/// would then be submitted as if the user had ordered it.
TEST_F(CacheFileTest, MalformedPendingCustomOrderIsRejectedWhole) {
  const QString malformed = writeFile(QStringLiteral("pending_bad.json"),
                                      R"({"order": ["tt_a", 1]})");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(malformed).has_value());

  const QString notAnArray =
      writeFile(QStringLiteral("pending_object.json"), R"({"order": {"0": "tt_a"}})");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(notAnArray).has_value());

  const QByteArray legacyBytes = R"json({"order":["tt_a"]})json";
  const QString legacy = writeFile(QStringLiteral("legacy_pending_order.json"), legacyBytes);
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(legacy).has_value());
  QFile unchanged(legacy);
  ASSERT_TRUE(unchanged.open(QIODevice::ReadOnly));
  EXPECT_THAT(unchanged.readAll(), Eq(legacyBytes));

  const QString missingGeneration = writeFile(
      QStringLiteral("missing_generation.json"),
      R"json({"order":["tt_a"],"destination":"http://library-one/api"})json");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(missingGeneration).has_value());

  const QString emptyDestination = writeFile(
      QStringLiteral("empty_destination_order.json"),
      R"json({"order":["tt_a"],"destination":" ","generation":1})json");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(emptyDestination).has_value());

  const QString invalidGeneration = writeFile(
      QStringLiteral("fractional_generation.json"),
      R"json({"order":["tt_a"],"destination":"http://library-one/api","generation":1.5})json");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(invalidGeneration).has_value());

  const QString unknownKey = writeFile(
      QStringLiteral("unknown_order_key.json"),
      R"json({"order":["tt_a"],"destination":"http://library-one/api","generation":1,"extra":true})json");
  EXPECT_FALSE(WatchlistCache::loadPendingCustomOrder(unknownKey).has_value());
}

TEST_F(CacheFileTest, LoadTreatsMissingAndMalformedFilesAsEmpty) {
  EXPECT_THAT(WatchlistCache::load(path(QStringLiteral("absent.json"))), SizeIs(0));

  const QString broken = writeFile(QStringLiteral("broken.json"), R"({"not": "a list"})");
  EXPECT_THAT(WatchlistCache::load(broken), SizeIs(0));
}

TEST_F(CacheFileTest, SaveReportsAFailedFileStoreWrite) {
  const QString blockedParent = writeFile(QStringLiteral("not-a-directory"), "blocker");
  const QString cachePath = blockedParent + QStringLiteral("/cache.json");

  EXPECT_FALSE(WatchlistCache::save({}, cachePath));
  QFile blockerFile(blockedParent);
  ASSERT_TRUE(blockerFile.open(QIODevice::ReadOnly));
  EXPECT_EQ(blockerFile.readAll(), QByteArray("blocker"));
}

class CacheStoreTest : public testing::Test {
protected:
  MockStore m_store;
  const QString m_path = QStringLiteral("/cache/watchlist_cache.json");
};

TEST_F(CacheStoreTest, SaveReportsAFailedWrite) {
  EXPECT_CALL(m_store, write(Eq(m_path), _)).WillOnce(Return(false));
  EXPECT_FALSE(WatchlistCache::save({}, m_path, m_store));
}

TEST_F(CacheStoreTest, PendingCustomOrderReportsAFailedWrite) {
  EXPECT_CALL(m_store, write(Eq(m_path), _)).WillOnce(Return(false));
  WatchlistCache::PendingCustomOrder pending;
  pending.order = {QStringLiteral("tt_a")};
  pending.destination = QStringLiteral("http://library-one/api");
  pending.generation = 1;
  EXPECT_FALSE(WatchlistCache::savePendingCustomOrder(pending, m_path, m_store));
}

TEST_F(CacheStoreTest, PendingCustomOrderDoesNotSaveWithoutDestinationOrGeneration) {
  EXPECT_CALL(m_store, write(_, _)).Times(0);
  WatchlistCache::PendingCustomOrder pending;
  pending.order = {QStringLiteral("tt_a")};
  EXPECT_FALSE(WatchlistCache::savePendingCustomOrder(pending, m_path, m_store));
  pending.destination = QStringLiteral("http://library-one/api");
  EXPECT_FALSE(WatchlistCache::savePendingCustomOrder(pending, m_path, m_store));
}

TEST_F(CacheStoreTest, PendingItemEditQueueReportsAFailedWrite) {
  EXPECT_CALL(m_store, write(Eq(m_path), _)).WillOnce(Return(false));
  const WatchlistCache::PendingItemEdit edit{
      QStringLiteral("operation-one"), QStringLiteral("tt_a"),
      QStringLiteral("http://library-one/api"),
      {{QStringLiteral("notes"), QStringLiteral("note")}}};
  EXPECT_FALSE(WatchlistCache::savePendingItemEdits({edit}, m_path, m_store));
}

TEST_F(CacheStoreTest, LoadIgnoresContentThatIsNotAnArrayOfObjects) {
  EXPECT_CALL(m_store, read(Eq(m_path))).WillOnce(Return(QByteArray("[1, 2, 3]")));
  EXPECT_THAT(WatchlistCache::load(m_path, m_store), SizeIs(0));
}

TEST_F(CacheStoreTest, LoadIgnoresContentThatIsNotJson) {
  EXPECT_CALL(m_store, read(Eq(m_path))).WillOnce(Return(QByteArray("not json")));
  EXPECT_THAT(WatchlistCache::load(m_path, m_store), SizeIs(0));
}

} // namespace
