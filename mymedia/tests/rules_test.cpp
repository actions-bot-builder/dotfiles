#include "core/models.h"
#include "rules/rulebuilderwidget.h"
#include "support/test_support.h"
#include "watchlist/model/watchlistmodel.h"
#include "rules/watchlistrule.h"
#include "rules/watchlistwording.h"

#include <common-qt/combo_box_delegate.h>
#include <common-qt/json_store.h>
#include <common-qt/table_widget.h>

#include <common-qt/widgets.h>
#include <QComboBox>
#include <QFile>
#include <QJsonDocument>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QtTest>


static QList<WatchlistRule> loadShippedRules();

class RulesTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void init();
  void testRulePriorities_data();
  void testRulePriorities();
  void testTrackedSeasonRule();
  void testNewSeasonAlertNeedsAReleaseAfterTheWatchedMark();
  void testNewSeasonAfterSixMonthsBeatsWatching();
  void testShippedAiringRulesMatchOnlyTheOngoingSeason();
  void testShippedStaleWatchingRule();
  void testOngoingSeasonPlaybackIsNotANewSeason();
  void testAlertRulesOutrankInformationalAiring();
  void testShelvedShowWithAiredNewSeasonKeepsItsShelfBadge();
  void testKnownNewerSeasonOutranksAStaleCompletionMark();
  void testRealWatchOrderAlerts();
  void testShippedRulesExhaustively();
  void testConditionEvaluators_data();
  void testConditionEvaluators();
  void testConditionEvaluationEdgeCases();
  void testRuleSchemaConditionCoverage();
  void testRuleSchemaPlaceholders();
  void testDefaultRulesUseSchema();
  void testRuleBuilderPreservesEveryCondition();
  void testRuleBuilderKeepsNegativePriority();
  void testRuleBuilderFieldOrderAndValueEditors();
  void testRuleBuilderConditionsHoverDoesNotEdit();
  void testRuleBuilderResizableTableAndPrecedenceDrag();
  void testRuleBuilderDiffPreview();
  void testApplyAndSaveReviewDialog_data();
  void testApplyAndSaveReviewDialog();
  void testPlaybackHistoryConditions();
  void testTemplateExpansion();
  void testReadingWordingReplacesVideoWording();
  void testRuleValidation();
  void testPersistenceRoundtrip();
  void testSaveKeepsANewerFileIntact();
  void testRuleSaveDoesNotDropUnsupportedData();
  void testWordingSaveKeepsANewerFileIntact();
  void testWordingSaveDoesNotDropUnsupportedData();
  void testLoadDropsRulesItCannotEvaluate();
  void testUnconditionalRuleMustBeLast();
  void testSavesStayInsideTheTestSandbox();
  void testCustomOrderingTakesPrecedence();
  void testModelReactsToRuleChanges();
  void testDaemonDerivedEvaluationIsUsedWhenPresent();
  void testStripeAndBadgeShareRuleColor();
  void testRuleBuilderUndoRedo();
  void testRuleBuilderConditionEditsAreUndoable();
  void testRuleBuilderUndoBranchClearedByNewEdits();
  void testRuleBuilderNoOpDoesNotCreateHistory();
  void testMultiMediaRuleEvaluation();
  void testInProgressRulesDeriveFromTheMedium();
  void testRuleBuilderTemplateCompletersAttached();

private:
  /// The builder saves through the engine's default path. Without a sandbox
  /// path, running this suite rewrites the user's real watchlist_rules.json.
  QTemporaryDir m_rulesDir;
};

void RulesTest::initTestCase() {
  QVERIFY(m_rulesDir.isValid());
  RuleEngine::instance().load(m_rulesDir.filePath(QStringLiteral("watchlist_rules.json")));
  RuleEngine::instance().resetToDefaults();
}

void RulesTest::init() {
  // A test may load its own rule file; the next one still saves into the
  // sandbox instead of the user's real watchlist_rules.json.
  RuleEngine::instance().load(m_rulesDir.filePath(QStringLiteral("watchlist_rules.json")));
}

void RulesTest::testRulePriorities_data() {
  QTest::addColumn<QString>("id");
  QTest::addColumn<uint>("watched");
  QTest::addColumn<uint>("latest");
  QTest::addColumn<QString>("nextAir");
  QTest::addColumn<uint>("nextUnit");
  QTest::addColumn<bool>("backlog");
  QTest::addColumn<bool>("resetProgress");
  QTest::addColumn<bool>("isDeleted");
  QTest::addColumn<bool>("isIgnored");
  QTest::addColumn<int>("expectedPriority");

  const auto add = [](const char *name, uint watched, uint latest, const QString &nextAir,
                      uint nextUnit, bool backlog, bool resetProgress, bool isDeleted,
                      bool isIgnored, int expectedPriority) {
    QTest::newRow(name) << name << watched << latest << nextAir << nextUnit << backlog
                        << resetProgress << isDeleted << isIgnored << expectedPriority;
  };

  const QString upcoming = QDate::currentDate().addDays(30).toString(Qt::ISODate);
  add("deleted", 0, 0, QString(), 0, false, false, true, false, 100);
  add("ignored", 0, 0, QString(), 0, false, false, false, true, 90);
  add("new-season", 1, 2, QString(), 0, false, false, false, false, 0);
  add("premiere", 3, 3, upcoming, 0, false, false, false, false, 1);
  add("backlog", 1, 2, QString(), 0, true, false, false, false, 2);
  add("backlog-new-season", 1, 2, QString(), 0, true, false, false, false, 2);
  add("unwatched-backlog", 0, 1, QString(), 0, true, false, false, false, 2);
  add("unwatched", 0, 1, QString(), 0, false, false, false, false, 3);
  add("up-to-date", 1, 1, QString(), 0, false, false, false, false, 4);
  add("unwatched-premiere", 0, 0, upcoming, 1, false, true, false, false, 1);
  add("watched-latest-next-season", 2, 2, upcoming, 3, false, false, false, false, 1);
  add("returning-unwatched", 0, 2, upcoming, 3, false, true, false, false, 1);
  add("multiple-seasons-behind", 1, 3, QString(), 0, false, false, false, false, 3);
}

void RulesTest::testRulePriorities() {
  QFETCH(QString, id);
  QFETCH(uint, watched);
  QFETCH(uint, latest);
  QFETCH(QString, nextAir);
  QFETCH(uint, nextUnit);
  QFETCH(bool, backlog);
  QFETCH(bool, resetProgress);
  QFETCH(bool, isDeleted);
  QFETCH(bool, isIgnored);
  QFETCH(int, expectedPriority);

  RuleEngine::instance().resetToDefaults();
  MediaItem show = makeShow(id, id, watched, latest, nextAir);
  show.isBacklog = backlog;
  show.isDeleted = isDeleted;
  show.isIgnored = isIgnored;
  if (resetProgress) {
    show.progress.reset();
    show.totalUnits.reset();
  }
  if (id == QStringLiteral("new-season")) {
    // A NEW SEASON is only news when its release came after the last watched
    // mark; without the dates this row is just a backlog season.
    show.progressUpdatedAt = QDateTime::currentDateTimeUtc().addDays(-10);
    show.lastAirDate =
        QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
  }
  if (nextUnit > 0) {
    show.nextReleaseUnit = nextUnit;
  }

  QCOMPARE(RuleEngine::instance().evaluate(show).priority, expectedPriority);
}

void RulesTest::testTrackedSeasonRule() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  const QString yesterday = QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
  struct StepCase {
    bool track;
    std::optional<quint32> season;
    QString date;
    quint32 progress;
    int expectedPri;
    QString expectedBadge;
  };
  const QList<StepCase> steps = {
      {false, 5, yesterday, 0, 3, QString()},
      {true, 5, yesterday, 0, 0, QStringLiteral("NEW SEASON")},
      {true, 5, yesterday, 5, 4, QStringLiteral("COMPLETED")},
      {true, std::nullopt, QString(), 0, 3, QString()}};

  for (const auto &step : steps) {
    MediaItem show;
    show.title = "Tracked Series";
    show.type = QStringLiteral("tv");
    show.totalUnits = 5;
    show.trackNextSeason = step.track;
    show.premiereStartedSeason = step.season;
    show.premiereStartedDate = step.date;
    show.progress = step.progress;
    auto res = engine.evaluate(show);
    QCOMPARE(res.priority, step.expectedPri);
    QCOMPARE(res.badgeText, step.expectedBadge);
  }
}

/// Marking the seasons already watched is an acknowledgement: the NEW SEASON
/// badge is for releases that arrived after that mark, never for a back
/// catalogue the user simply has not ticked off yet. Otherwise every show the
/// user is in the middle of is permanently flagged as having a new season.
void RulesTest::testNewSeasonAlertNeedsAReleaseAfterTheWatchedMark() {
  // The badges come from the user's shipped rules, so the regression is
  // asserted against that exact rule set rather than the built-in fallback.
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QDate today = QDateTime::currentDateTimeUtc().date();
  const QDateTime mark = QDateTime::currentDateTimeUtc().addDays(-30);
  MediaItem show = makeShow("tt_new_season_mark", "Long Runner", 4, 5);
  show.progressUpdatedAt = mark;

  // Season 5 finished airing before the mark: it is not news.
  show.lastAirDate = mark.date().addDays(-60).toString(Qt::ISODate);
  QVERIFY(!show.hasSeasonAiredAfterMark());
  auto known = engine.evaluate(show);
  QCOMPARE(known.priority, 1);
  QCOMPARE(known.badgeText, QStringLiteral("WATCHING"));

  // Something of this show arrived after the mark: a valid NEW SEASON.
  show.lastAirDate = today.addDays(-1).toString(Qt::ISODate);
  QVERIFY(show.hasSeasonAiredAfterMark());
  auto fresh = engine.evaluate(show);
  QCOMPARE(fresh.priority, 0);
  QCOMPARE(fresh.badgeText, QStringLiteral("NEW SEASON"));

  // A real-world item the user is actively watching: six Example Franchise seasons known,
  // five marked, and the newest episode aired before the mark.
  MediaItem jojo = makeShow("tt38268282", "Example Franchise", 5, 6);
  jojo.progressUpdatedAt = QDateTime::fromString(QStringLiteral("2026-11-11T17:58:08Z"),
                                                 Qt::ISODate);
  jojo.lastAirDate = QStringLiteral("2026-11-06");
  QVERIFY(!jojo.hasSeasonAiredAfterMark());
  auto jojoResult = engine.evaluate(jojo);
  QCOMPARE(jojoResult.badgeText, QStringLiteral("WATCHING"));

  // Payloads from before the daemon journaled the mark fall back to completion,
  // playback and, only once progress exists, the last data change.
  MediaItem legacy = makeShow("tt_legacy_mark", "Legacy Mark", 4, 5);
  legacy.lastWatchedAt = mark;
  QCOMPARE(legacy.lastWatchedMark(), mark);
  legacy.lastWatchedAt = QDateTime();
  legacy.updatedAt = mark;
  QCOMPARE(legacy.lastWatchedMark(), mark);
  legacy.progress = 0;
  legacy.updatedAt = QDateTime();
  QVERIFY(!legacy.lastWatchedMark().isValid());
  QVERIFY(!legacy.hasSeasonAiredAfterMark());
}

/// A season that arrives long after the user marked the previous one is real
/// news, not "currently watching" catch-up: with more than six months since the
/// mark, the row must read NEW SEASON even when several seasons are behind.
void RulesTest::testNewSeasonAfterSixMonthsBeatsWatching() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QDateTime now = QDateTime::currentDateTimeUtc();
  MediaItem show = makeShow("tt_long_break", "Long Break", 1, 3);
  show.lastAirDate = now.date().addDays(-1).toString(Qt::ISODate);

  // Marked seven months ago: a new season is an alert.
  show.progressUpdatedAt = now.addMonths(-7);
  QVERIFY(show.hasSeasonAiredAfterMark());
  const auto alert = engine.evaluate(show);
  QCOMPARE(alert.priority, 0);
  QCOMPARE(alert.badgeText, QStringLiteral("NEW SEASON"));

  // Marked recently: the same show is just being watched.
  show.progressUpdatedAt = now.addMonths(-1);
  const auto watching = engine.evaluate(show);
  QCOMPARE(watching.priority, 1);
  QCOMPARE(watching.badgeText, QStringLiteral("WATCHING"));
}

/// Fixtures contain provider responses plus synthetic watch-order records.
static QJsonObject readFixtureObject(const QString &relativePath) {
  const QString path = QFINDTESTDATA(relativePath);
  if (path.isEmpty()) {
    return {};
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QJsonDocument::fromJson(file.readAll()).object();
}

static QJsonObject findOrderEntry(const QJsonObject &record, const QString &id) {
  const QJsonArray items = record.value(QStringLiteral("items")).toArray();
  for (const auto &value : items) {
    const QJsonObject entry = value.toObject();
    if (entry.value(QStringLiteral("id")).toString() == id) {
      return entry;
    }
  }
  return {};
}

static QJsonObject syntheticTVSnapshot(const QString &id, const QString &title, int progress,
                                       int totalUnits) {
  return {{QStringLiteral("id"), id},
          {QStringLiteral("type"), QStringLiteral("tv")},
          {QStringLiteral("title"), title},
          {QStringLiteral("progress"), progress},
          {QStringLiteral("total_units"), totalUnits},
          {QStringLiteral("unit_name"), QStringLiteral("Season")},
          {QStringLiteral("status"), QStringLiteral("Running")}};
}

/// Loads the checked-in snapshot of the shipped rules. Validation runs here so
/// a malformed rule fails with the rule name and both the real-data tests and
/// the exhaustive rule sweep evaluate exactly the same rule set.
static QList<WatchlistRule> loadShippedRules() {
  const QString path = QFINDTESTDATA("fixtures/watchlist_rules.json");
  QList<WatchlistRule> rules;
  if (path.isEmpty()) {
    return rules;
  }
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return rules;
  }
  const QJsonArray rulesJson =
      QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("rules")).toArray();
  for (const auto &value : rulesJson) {
    const WatchlistRule rule = WatchlistRule::fromJsonObject(value.toObject());
    if (!RuleEngine::validateRule(rule).isEmpty()) {
      qWarning("invalid shipped rule %s: %s", qPrintable(rule.name),
               qPrintable(RuleEngine::validateRule(rule)));
      return {};
    }
    rules.append(rule);
  }
  return rules;
}

/// One item that every condition of a shipped rule accepts, and the playback
/// timestamp its conditions were written against.
struct ShippedRuleCase {
  QString rule;
  MediaItem item;
  QDateTime lastPlayed;
};

/// The integer a condition must read to stop matching: the smallest change in
/// the wrong direction for its operator. When the current value already sits on
/// the boundary this returns exactly the boundary, which is what makes
/// `greater_than 0` and `less_equals 180` falsifiable.
static int failedIntegerFor(RuleSchema::Operator op, int rhs) {
  switch (op) {
  case RuleSchema::Operator::Equals:
    return rhs + 1;
  case RuleSchema::Operator::NotEquals:
    return rhs;
  case RuleSchema::Operator::GreaterThan:
    return rhs;
  case RuleSchema::Operator::GreaterEquals:
    return rhs - 1;
  case RuleSchema::Operator::LessThan:
    return rhs;
  case RuleSchema::Operator::LessEquals:
    return rhs + 1;
  default:
    return rhs + 1;
  }
}

/// Forces a boolean field to `target`. Derived flags (is_movie, is_watched,
/// is_reading, the premiere flags) are driven through the media fields they are
/// computed from, so the test cannot set a flag the app would never produce.
static bool setBooleanField(MediaItem &item, QDateTime &lastPlayed, const QString &field,
                            bool target) {
  if (field == QStringLiteral("is_movie")) {
    item.type = target ? QStringLiteral("movie") : QStringLiteral("tv");
    return true;
  }
  if (field == QStringLiteral("is_backlog")) {
    item.isBacklog = target;
    return true;
  }
  if (field == QStringLiteral("is_ignored")) {
    item.isIgnored = target;
    return true;
  }
  if (field == QStringLiteral("is_deleted")) {
    item.isDeleted = target;
    return true;
  }
  if (field == QStringLiteral("track_next_season")) {
    item.trackNextSeason = target;
    return true;
  }
  if (field == QStringLiteral("is_watched") || field == QStringLiteral("is_completed")) {
    if (target) {
      item.completedAt = QDateTime::currentDateTimeUtc();
      // A show is completed by its counters, so a partial progress value must
      // be raised to the total for is_watched to become true.
      if (item.isTV() && item.totalUnits.has_value()) {
        item.progress = item.totalUnits;
      }
    } else {
      item.completedAt = QDateTime();
      const quint32 watched = item.progress.value_or(0);
      if (!item.totalUnits.has_value() || item.totalUnits.value() <= watched) {
        item.totalUnits = watched + 1;
      }
    }
    return true;
  }
  if (field == QStringLiteral("is_reading")) {
    item.type = target ? QStringLiteral("book") : QStringLiteral("tv");
    return true;
  }
  if (field == QStringLiteral("is_in_progress")) {
    item.completedAt = QDateTime();
    if (target) {
      item.type = QStringLiteral("book");
      item.progress = 1;
      item.totalUnits = 2;
    } else {
      item.progress = 0;
      item.status.clear();
    }
    return true;
  }
  if (field == QStringLiteral("has_local_media")) {
    item.localPath = target ? QStringLiteral("/media/exists") : QString();
    return true;
  }
  if (field == QStringLiteral("has_playback_history")) {
    lastPlayed = target ? QDateTime::currentDateTimeUtc().addDays(-2) : QDateTime();
    return true;
  }
  if (field == QStringLiteral("is_watching_latest_season")) {
    item.type = QStringLiteral("tv");
    quint32 latest = item.totalUnits.value_or(0);
    if (latest == 0) {
      latest = item.progress.value_or(0) + 1;
      item.totalUnits = latest;
    }
    item.lastWatchedPath =
        target ? QStringLiteral("Show.S%1E01.mkv").arg(latest, 2, 10, QLatin1Char('0')) : QString();
    return true;
  }
  if (field == QStringLiteral("has_upcoming_release")) {
    // The negative case is an announced-but-undated season ("TBA"), which is
    // not a scheduled release any more than a missing date is.
    item.nextReleaseDate =
        target ? QDateTime::currentDateTimeUtc().date().addDays(30).toString(Qt::ISODate)
               : QStringLiteral("TBA");
    return true;
  }
  if (field == QStringLiteral("has_upcoming_premiere")) {
    item.type = QStringLiteral("tv");
    item.isBacklog = false;
    item.premiereStartedSeason.reset();
    item.premiereStartedDate.clear();
    if (target) {
      const quint32 watched = item.progress.value_or(3);
      item.progress = watched;
      item.totalUnits = watched;
      item.nextReleaseUnit = watched + 1;
      item.nextReleaseDate =
          QDateTime::currentDateTimeUtc().date().addDays(30).toString(Qt::ISODate);
    } else {
      item.nextReleaseDate.clear();
      item.nextReleaseUnit.reset();
    }
    return true;
  }
  if (field == QStringLiteral("premiere_has_started")) {
    item.type = QStringLiteral("tv");
    if (target) {
      item.premiereStartedSeason = item.progress.value_or(0) + 1;
      item.premiereStartedDate =
          QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
    } else {
      item.premiereStartedDate.clear();
    }
    return true;
  }
  if (field == QStringLiteral("has_tracked_season_aired")) {
    item.type = QStringLiteral("tv");
    item.trackNextSeason = target;
    if (target) {
      item.premiereStartedSeason = item.progress.value_or(0) + 1;
    }
    return true;
  }
  if (field == QStringLiteral("season_aired_after_mark")) {
    if (target) {
      item.progressUpdatedAt = QDateTime::currentDateTimeUtc().addDays(-10);
      item.lastAirDate =
          QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
    } else {
      item.lastAirDate.clear();
    }
    return true;
  }
  return false;
}

/// Forces an integer field to `value`, through the media fields it is derived
/// from (seasons_behind is latest minus watched, the day fields are dates).
static bool setIntegerField(MediaItem &item, QDateTime &lastPlayed, const QString &field,
                            int value) {
  const quint32 unsignedValue = static_cast<quint32>(std::max(0, value));
  if (field == QStringLiteral("watched_seasons") || field == QStringLiteral("progress")) {
    item.progress = unsignedValue;
    return true;
  }
  if (field == QStringLiteral("latest_seasons") || field == QStringLiteral("total_units")) {
    item.totalUnits = unsignedValue;
    return true;
  }
  if (field == QStringLiteral("seasons_behind")) {
    item.totalUnits = item.progress.value_or(0) + unsignedValue;
    return true;
  }
  if (field == QStringLiteral("days_since_played")) {
    lastPlayed =
        value >= 365000 ? QDateTime() : QDateTime::currentDateTimeUtc().addDays(-unsignedValue);
    return true;
  }
  if (field == QStringLiteral("days_since_mark")) {
    const QDateTime mark =
        value >= 365000 ? QDateTime() : QDateTime::currentDateTimeUtc().addDays(-unsignedValue);
    item.progressUpdatedAt = mark;
    item.completedAt = QDateTime();
    item.lastWatchedAt = QDateTime();
    return true;
  }
  if (field == QStringLiteral("days_until_next_release")) {
    if (value >= 365000) {
      item.nextReleaseDate.clear();
    } else {
      item.nextReleaseDate =
          QDateTime::currentDateTimeUtc().date().addDays(value).toString(Qt::ISODate);
    }
    return true;
  }
  return false;
}

static bool breakTextField(MediaItem &item, const RuleCondition &condition) {
  QString *target = nullptr;
  if (condition.field == QStringLiteral("type")) {
    target = &item.type;
  } else if (condition.field == QStringLiteral("status")) {
    target = &item.status;
  }
  if (!target) {
    return false;
  }
  const QString value = condition.value.toString();
  switch (RuleSchema::op(condition.op)->op) {
  case RuleSchema::Operator::Equals:
    *target = value + QStringLiteral("_other");
    return true;
  case RuleSchema::Operator::NotEquals:
    *target = value;
    return true;
  case RuleSchema::Operator::Contains:
    target->clear();
    return true;
  case RuleSchema::Operator::NotContains:
    *target = value;
    return true;
  default:
    return false;
  }
}

static bool breakTags(MediaItem &item, const RuleCondition &condition) {
  const QString value = condition.value.toString();
  switch (RuleSchema::op(condition.op)->op) {
  case RuleSchema::Operator::Equals:
    item.tags = {value + QStringLiteral("_other")};
    return true;
  case RuleSchema::Operator::NotEquals:
    item.tags = {value};
    return true;
  case RuleSchema::Operator::Contains: {
    QStringList kept;
    for (const QString &tag : item.tags) {
      if (tag.compare(value, Qt::CaseInsensitive) != 0) {
        kept.append(tag);
      }
    }
    item.tags = kept;
    return true;
  }
  case RuleSchema::Operator::NotContains:
    if (!item.tags.contains(value, Qt::CaseInsensitive)) {
      item.tags.append(value);
    }
    return true;
  default:
    return false;
  }
}

/// Falsifies exactly one condition on an otherwise-matching item. A condition
/// that cannot be falsified fails the test: it is either a tautology or a field
/// the schema gained without this helper learning how to drive it.
static bool breakCondition(MediaItem &item, QDateTime &lastPlayed, const RuleCondition &condition) {
  const RuleSchema::FieldSpec *spec = RuleSchema::field(condition.field);
  const RuleSchema::OperatorSpec *opSpec = RuleSchema::op(condition.op);
  if (!spec || !opSpec) {
    return false;
  }
  switch (spec->type) {
  case RuleSchema::FieldType::Boolean: {
    const bool desired = opSpec->op == RuleSchema::Operator::NotEquals ? condition.value.toBool()
                                                                       : !condition.value.toBool();
    return setBooleanField(item, lastPlayed, spec->name, desired);
  }
  case RuleSchema::FieldType::Integer:
    return setIntegerField(item, lastPlayed, spec->name,
                           failedIntegerFor(opSpec->op, condition.value.toInt()));
  case RuleSchema::FieldType::Text:
    return breakTextField(item, condition);
  case RuleSchema::FieldType::Tags:
    return breakTags(item, condition);
  }
  return false;
}

/// One matching item per shipped rule. The fixture is the user's real rule set,
/// so a new rule fails the exhaustive test until it gets a case here.
static QList<ShippedRuleCase> shippedRuleCases() {
  const QDate today = QDateTime::currentDateTimeUtc().date();
  const QString future = today.addDays(30).toString(Qt::ISODate);
  const QString yesterday = today.addDays(-1).toString(Qt::ISODate);
  const QDateTime twoDaysAgo = QDateTime::currentDateTimeUtc().addDays(-2);

  QList<ShippedRuleCase> cases;
  const auto add =
      [&cases](const char *rule, const char *type, const std::function<void(MediaItem &)> &fill,
               const QDateTime &played = QDateTime()) {
        MediaItem item;
        item.id = QStringLiteral("case_") + QString::fromLatin1(rule);
        item.title = QString::fromLatin1(rule);
        item.type = QString::fromLatin1(type);
        fill(item);
        cases.append({QString::fromLatin1(rule), item, played});
      };
  const auto tv = [&](const char *rule, const std::function<void(MediaItem &)> &fill,
                      const QDateTime &played = QDateTime()) { add(rule, "tv", fill, played); };
  const auto mv = [&](const char *rule, const std::function<void(MediaItem &)> &fill) {
    add(rule, "movie", fill);
  };

  tv("rule_trash", [](MediaItem &i) { i.isDeleted = true; });
  tv("rule_ignored", [](MediaItem &i) { i.isIgnored = true; });
  tv("rule_shelf_new_season", [&](MediaItem &i) {
    i.tags = {"meh"}; i.progress = 1; i.totalUnits = 2;
    i.progressUpdatedAt = twoDaysAgo; i.lastAirDate = yesterday;
  });
  tv("rule_shelf", [](MediaItem &i) { i.tags = {"meh"}; i.progress = 2; i.totalUnits = 2; });
  tv("rule_airing", [](MediaItem &i) {
    i.tags = {"ANIME"}; i.status = "Airing"; i.progress = 1; i.totalUnits = 2;
  });
  tv("rule_airing_release", [&](MediaItem &i) {
    i.progress = 1; i.totalUnits = 2; i.nextReleaseDate = future;
  }, twoDaysAgo);
  tv("rule_tracked_season", [&](MediaItem &i) {
    i.progress = 1; i.totalUnits = 3; i.premiereStartedSeason = 2;
    i.premiereStartedDate = yesterday; i.trackNextSeason = true;
  });
  tv("rule_new_season", [&](MediaItem &i) {
    i.progress = 1; i.totalUnits = 2; i.progressUpdatedAt = twoDaysAgo; i.lastAirDate = yesterday;
  });
  tv("rule_new_season_after_break", [&](MediaItem &i) {
    i.progress = 1; i.totalUnits = 3;
    i.progressUpdatedAt = QDateTime::currentDateTimeUtc().addDays(-200); i.lastAirDate = yesterday;
  });
  tv("rule_started", [&](MediaItem &i) {
    i.progress = 2; i.totalUnits = 4; i.premiereStartedSeason = 3;
    i.premiereStartedDate = yesterday;
  });
  tv("rule_premiere", [&](MediaItem &i) {
    i.progress = 3; i.totalUnits = 3; i.nextReleaseDate = future;
    i.nextReleaseUnit = 4; i.trackNextSeason = true;
  });
  tv("rule_watching", [](MediaItem &i) { i.progress = 1; i.totalUnits = 3; });
  // Mid-season, last played over a month ago: still watching, just not lately.
  tv("rule_watching_stale", [](MediaItem &i) { i.progress = 2; i.totalUnits = 3; },
     QDateTime::currentDateTimeUtc().addDays(-40));
  tv("rule_watching_playback", [](MediaItem &i) { i.progress = 0; i.totalUnits = 1; }, twoDaysAgo);
  tv("rule_watching_tag", [](MediaItem &i) {
    i.tags = {"watching"}; i.progress = 2; i.totalUnits = 2;
  });
  tv("rule_backlog_rewatch", [](MediaItem &i) {
    i.isBacklog = true; i.progress = 2; i.totalUnits = 2;
  });
  mv("rule_backlog_watched_movie", [](MediaItem &i) {
    i.isBacklog = true; i.progress = 1; i.totalUnits = 1;
  });
  mv("rule_backlog_movie", [](MediaItem &i) { i.isBacklog = true; i.progress = 0; i.totalUnits = 1; });
  tv("rule_backlog", [](MediaItem &i) { i.isBacklog = true; i.progress = 0; i.totalUnits = 2; });
  mv("rule_pending_movie", [](MediaItem &i) { i.progress = 0; i.totalUnits = 1; });
  tv("rule_unwatched_series", [](MediaItem &i) { i.progress = 0; i.totalUnits = 1; });
  tv("rule_uptodate", [](MediaItem &i) { i.progress = 2; i.totalUnits = 2; });
  tv("rule_1793895657474", [](MediaItem &i) {
    i.isBacklog = true; i.progress = 0; i.totalUnits = 2;
  }, twoDaysAgo);

  return cases;
}

/// evaluate() returns the first matching rule, so a rule placed above the
/// alerts decides the badge for everything it accepts. The AIRING rules are
/// informational and accept every anime on the air, which used to swallow the
/// NEW SEASON alert for exactly the shows it exists for. A premiered season the
/// user tracks must outrank them, including on a shelved ("meh") show.
void RulesTest::testAlertRulesOutrankInformationalAiring() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QDate today = QDateTime::currentDateTimeUtc().date();
  MediaItem tracked = makeShow("tt_anime_tracked", "Tracked Anime", 1, 2);
  tracked.tags = {QStringLiteral("ANIME")};
  tracked.status = QStringLiteral("Airing");
  tracked.trackNextSeason = true;
  tracked.premiereStartedSeason = 2;
  tracked.premiereStartedDate = today.addDays(-3).toString(Qt::ISODate);
  QVERIFY(tracked.hasTrackedSeasonAired());

  const auto result = engine.evaluate(tracked);
  QCOMPARE(result.badgeText, QStringLiteral("NEW SEASON"));
  QCOMPARE(result.subtitle, QStringLiteral("Season 2 aired  •  Tracked"));

  // Shelving a show means "do not chase this", not "hide that the season I
  // asked to track has started".
  MediaItem shelvedTracked = tracked;
  shelvedTracked.id = QStringLiteral("tt_anime_meh_tracked");
  shelvedTracked.tags = {QStringLiteral("ANIME"), QStringLiteral("meh")};
  QCOMPARE(engine.evaluate(shelvedTracked).badgeText, QStringLiteral("NEW SEASON"));

  // Without the opt-in the same items keep their informative badge.
  MediaItem untracked = tracked;
  untracked.id = QStringLiteral("tt_anime_untracked");
  untracked.trackNextSeason = false;
  untracked.premiereStartedSeason.reset();
  untracked.premiereStartedDate.clear();
  QCOMPARE(engine.evaluate(untracked).badgeText, QStringLiteral("AIRING"));

  MediaItem shelvedUntracked = shelvedTracked;
  shelvedUntracked.trackNextSeason = false;
  shelvedUntracked.premiereStartedSeason.reset();
  shelvedUntracked.premiereStartedDate.clear();
  QCOMPARE(engine.evaluate(shelvedUntracked).badgeText, QStringLiteral("MEH"));
}

void RulesTest::testRealWatchOrderAlerts() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");

  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  // The provider record supplies an aired second season. The watchlist item is
  // synthetic so this test does not publish any local viewing history.
  const QJsonObject girlfriendSnapshot =
      syntheticTVSnapshot(QStringLiteral("test:series-a"), QStringLiteral("Example Series"), 2, 2);
  const QJsonObject girlfriendRecord =
      readFixtureObject("fixtures/watch_order_sample_aired_sequel.json");
  QVERIFY(!girlfriendSnapshot.isEmpty());
  QVERIFY(!girlfriendRecord.isEmpty());
  const QJsonObject girlfriendSeason2 = findOrderEntry(girlfriendRecord, QStringLiteral("154692"));
  QVERIFY(!girlfriendSeason2.isEmpty());
  const QString girlfriendPremiere =
      girlfriendSeason2.value(QStringLiteral("start_date")).toString();
  QCOMPARE(girlfriendPremiere, QStringLiteral("2023-10-07"));

  MediaItem girlfriend = MediaItem::fromJsonObject(girlfriendSnapshot);
  QCOMPARE(girlfriend.progress.value_or(0), 2u);
  QCOMPARE(girlfriend.totalUnits.value_or(0), 2u);

  MediaItem started = girlfriend;
  started.progress = 1;
  started.totalUnits = 2;
  started.completedAt = QDateTime();
  started.status = QStringLiteral("Running");
  started.premiereStartedSeason = 2;
  started.premiereStartedDate = girlfriendPremiere;
  started.trackNextSeason = true;
  QVERIFY(started.hasTrackedSeasonAired());
  QVERIFY(started.hasUnacknowledgedPremiere());
  const auto startedResult = engine.evaluate(started);
  QCOMPARE(startedResult.priority, 0);
  QCOMPARE(startedResult.badgeText, QStringLiteral("NEW SEASON"));
  QVERIFY(startedResult.subtitle.contains(QStringLiteral("Season 2")));
  QVERIFY(startedResult.subtitle.contains(QStringLiteral("Tracked")));

  // The corrected state after TVMaze's real two-season list replaces the
  // phantom third season: a finished show with nothing announced must not
  // carry a season alert.
  MediaItem corrected = girlfriend;
  corrected.premiereStartedSeason.reset();
  corrected.premiereStartedDate.clear();
  corrected.nextReleaseDate.clear();
  corrected.nextReleaseUnit.reset();
  corrected.trackNextSeason = false;
  QVERIFY(corrected.isCompleted());
  QVERIFY(!corrected.hasTrackedSeasonAired());
  QVERIFY(!corrected.hasUnacknowledgedPremiere());
  const auto correctedResult = engine.evaluate(corrected);
  QVERIFY(correctedResult.priority >= 4);
  QVERIFY(correctedResult.badgeText != QStringLiteral("NEW SEASON"));
  QVERIFY(!correctedResult.badgeText.startsWith(QStringLiteral("Premiere")));

  // An announced sequel with neither format nor start date must stay TBA and
  // must not show a premiere badge until the provider dates the season.
  const QJsonObject jujutsuSnapshot =
      syntheticTVSnapshot(QStringLiteral("test:series-b"), QStringLiteral("Another Example"), 3, 3);
  const QJsonObject jujutsuRecord =
      readFixtureObject("fixtures/watch_order_sample_undated_sequel.json");
  QVERIFY(!jujutsuSnapshot.isEmpty());
  QVERIFY(!jujutsuRecord.isEmpty());
  const QJsonObject jujutsuUpcoming = findOrderEntry(jujutsuRecord, QStringLiteral("209895"));
  QVERIFY(!jujutsuUpcoming.isEmpty());
  QVERIFY(jujutsuUpcoming.value(QStringLiteral("format")).toString().isEmpty());
  QVERIFY(jujutsuUpcoming.value(QStringLiteral("start_date")).toString().isEmpty());
  QCOMPARE(jujutsuUpcoming.value(QStringLiteral("status")).toString(),
           QStringLiteral("NOT_YET_RELEASED"));

  MediaItem jujutsu = MediaItem::fromJsonObject(jujutsuSnapshot);
  QCOMPARE(jujutsu.progress.value_or(0), 3u);
  QCOMPARE(jujutsu.totalUnits.value_or(0), 3u);
  jujutsu.nextReleaseDate = QStringLiteral("TBA");
  jujutsu.nextReleaseUnit = jujutsu.progress.value_or(0) + 1;
  jujutsu.trackNextSeason = true;
  jujutsu.status = QStringLiteral("Upcoming");
  QVERIFY(jujutsu.trackNextSeason);
  QVERIFY(!MediaItem::hasUsableReleaseDate(jujutsu.nextReleaseDate));
  QVERIFY(!jujutsu.hasUnacknowledgedPremiere());
  const auto jujutsuResult = engine.evaluate(jujutsu);
  QCOMPARE(jujutsuResult.priority, 4);
  QCOMPARE(jujutsuResult.badgeText, QString());
  QCOMPARE(jujutsuResult.subtitle, QStringLiteral("Up to date"));

  // The same tracked season gains its premiere badge only once it is dated.
  MediaItem jujutsuDated = jujutsu;
  jujutsuDated.nextReleaseDate = QStringLiteral("2027-10-01");
  QVERIFY(MediaItem::hasUsableReleaseDate(jujutsuDated.nextReleaseDate));
  QVERIFY(jujutsuDated.hasUnacknowledgedPremiere());
  const auto jujutsuDatedResult = engine.evaluate(jujutsuDated);
  QCOMPARE(jujutsuDatedResult.priority, 1);
  QCOMPARE(jujutsuDatedResult.badgeText, QStringLiteral("Premiere: 01/10/2027"));

  // A completed item whose provider record dates the next season in the future
  // must keep its premiere alert.
  QJsonObject completedExample =
      syntheticTVSnapshot(QStringLiteral("test:series-c"), QStringLiteral("Example Completed"), 3, 3);
  completedExample.insert(QStringLiteral("status"), QStringLiteral("Ended"));
  completedExample.insert(QStringLiteral("completed_at"), QStringLiteral("2026-01-01T00:00:00Z"));
  const QJsonObject futureSeasonRecord =
      readFixtureObject("fixtures/watch_order_sample_future_season.json");
  QVERIFY(!completedExample.isEmpty());
  QVERIFY(!futureSeasonRecord.isEmpty());
  const QJsonObject futureSeason = findOrderEntry(futureSeasonRecord, QStringLiteral("217434"));
  QVERIFY(!futureSeason.isEmpty());
  QCOMPARE(futureSeason.value(QStringLiteral("format")).toString(), QStringLiteral("TV"));
  QCOMPARE(futureSeason.value(QStringLiteral("start_date")).toString(),
           QStringLiteral("2027-01-01"));
  QCOMPARE(futureSeason.value(QStringLiteral("status")).toString(),
           QStringLiteral("NOT_YET_RELEASED"));

  MediaItem completed = MediaItem::fromJsonObject(completedExample);
  QVERIFY(completed.isCompleted());
  QCOMPARE(completed.progress.value_or(0), 3u);
  QCOMPARE(completed.totalUnits.value_or(0), 3u);
  completed.nextReleaseDate = futureSeason.value(QStringLiteral("start_date")).toString();
  completed.nextReleaseUnit = completed.progress.value_or(0) + 1;
  completed.trackNextSeason = true;
  completed.status = QStringLiteral("Upcoming");
  QVERIFY(completed.hasUnacknowledgedPremiere());
  const auto completedResult = engine.evaluate(completed);
  QCOMPARE(completedResult.priority, 1);
  QCOMPARE(completedResult.badgeText, QStringLiteral("Premiere: 01/01/2027"));

  // A plain TV show whose provider payload has a dated future season.
  // Unlike an anime, TVMaze still owns its metadata, and it must alert from the
  // same next_release fields.
  const QJsonObject examplePayload = readFixtureObject("fixtures/tvmaze_future_season.json");
  QVERIFY(!examplePayload.isEmpty());
  const QJsonArray exampleSeasons = examplePayload.value(QStringLiteral("_embedded"))
                                     .toObject()
                                     .value(QStringLiteral("seasons"))
                                     .toArray();
  QString examplePremiere;
  for (const auto &value : exampleSeasons) {
    const QJsonObject season = value.toObject();
    if (season.value(QStringLiteral("number")).toInt() == 4) {
      examplePremiere = season.value(QStringLiteral("premiereDate")).toString();
    }
  }
  QCOMPARE(examplePremiere, QStringLiteral("2027-07-09"));

  MediaItem exampleSeries;
  exampleSeries.id = QStringLiteral("tt_example_series_t");
  exampleSeries.type = QStringLiteral("tv");
  exampleSeries.title = QStringLiteral("Example Series T");
  exampleSeries.progress = 3;
  exampleSeries.totalUnits = 3;
  exampleSeries.nextReleaseUnit = 4;
  exampleSeries.nextReleaseDate = examplePremiere;
  exampleSeries.trackNextSeason = true;
  exampleSeries.status = QStringLiteral("Upcoming");
  QVERIFY(exampleSeries.hasUnacknowledgedPremiere());
  const auto exampleResult = engine.evaluate(exampleSeries);
  QCOMPARE(exampleResult.priority, 1);
  QCOMPARE(exampleResult.badgeText, QStringLiteral("Premiere: 09/07/2027"));
}

void RulesTest::testShippedStaleWatchingRule() {
  // Mid-season titles that were last played long ago keep their WATCHING
  // family badge but sort as the stale tier, which shares its priority with
  // BACKLOG, so the shipped rank alone decides the order between them.
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");

  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  WatchlistModel model;
  model.setSortByRecentlyWatched(false);

  struct Case {
    const char *id;
    const char *title;
    unsigned progress;
    unsigned totalUnits;
    bool backlog;
    int playedDaysAgo; // -1: never played
    const char *badge;
    int priority;
    int sortRank;
  } cases[] = {
      {"tt_recent", "Recent", 2, 3, false, 1, "WATCHING", 1, 0},
      {"tt_stale", "Stale", 2, 3, false, 40, "WATCHING (stale)", 2, 25},
      {"tt_never_played", "Never Played", 2, 3, false, -1, "WATCHING", 1, 0},
      {"tt_backlog_played", "Backlog Played", 2, 3, true, 90, "WATCHING (Backlog)", 2, 20},
      {"tt_backlog", "Backlog", 0, 3, true, -1, "BACKLOG", 2, 40},
  };

  const QDateTime now = QDateTime::currentDateTimeUtc();
  QHash<QString, QDateTime> playedAt;
  QList<MediaItem> shows;
  for (const Case &entry : cases) {
    MediaItem show = makeShow(QString::fromLatin1(entry.id), QString::fromLatin1(entry.title),
                              entry.progress, entry.totalUnits);
    show.isBacklog = entry.backlog;
    shows.append(show);
    if (entry.playedDaysAgo >= 0) {
      playedAt.insert(show.id, now.addDays(-entry.playedDaysAgo));
    }
  }

  for (int i = 0; i < int(std::size(cases)); ++i) {
    const Case &entry = cases[i];
    const MediaItem &show = shows.at(i);
    const RuleEngine::EvaluationResult result = engine.evaluate(show, playedAt.value(show.id));
    QVERIFY2(result.badgeText == QString::fromLatin1(entry.badge),
             qPrintable(show.id + ": " + result.badgeText));
    QCOMPARE(result.priority, entry.priority);
    QCOMPARE(result.sortRank, entry.sortRank);
  }

  // The daemon supplies already-merged playback in the item response.
  QList<MediaItem> daemonItems{shows.at(4), shows.at(1), shows.at(0), shows.at(3)};
  for (MediaItem &item : daemonItems) {
    item.lastWatchedAt = playedAt.value(item.id);
  }
  model.setShows(daemonItems);
  QTRY_COMPARE(model.rowCount(), 4);
  QTRY_COMPARE(idAt(model, 0), QStringLiteral("tt_recent"));
  QTRY_COMPARE(idAt(model, 1), QStringLiteral("tt_backlog_played"));
  QTRY_COMPARE(idAt(model, 2), QStringLiteral("tt_stale"));
  QCOMPARE(idAt(model, 3), QStringLiteral("tt_backlog"));

  // A drag outranks the rule's tie-break: the user put BACKLOG above the stale
  // title inside the shared tier, and that arrangement has to hold.
  model.setCustomOrder({QStringLiteral("tt_backlog"), QStringLiteral("tt_stale"),
                        QStringLiteral("tt_backlog_played"), QStringLiteral("tt_recent")});
  QCOMPARE(idAt(model, 0), QStringLiteral("tt_recent"));
  QCOMPARE(idAt(model, 1), QStringLiteral("tt_backlog"));
  QCOMPARE(idAt(model, 2), QStringLiteral("tt_stale"));
  QCOMPARE(idAt(model, 3), QStringLiteral("tt_backlog_played"));
}

/// Walks the whole shipped rule set: every rule must match its real-shaped
/// item, must lose the moment any single condition is falsified (no condition
/// may be a typo'd no-op), and must resolve through the engine in file order.
/// A rule the fixture gains without a case here fails, so alerts cannot quietly
/// stop matching when the rules are edited.
void RulesTest::testShippedRulesExhaustively() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");

  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreRules = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QList<ShippedRuleCase> cases = shippedRuleCases();
  QStringList caseIds;
  for (const auto &entry : cases) {
    caseIds.append(entry.rule);
    QVERIFY2(caseIds.count(entry.rule) == 1, qPrintable("duplicate case for " + entry.rule));
  }
  for (const auto &rule : rules) {
    QVERIFY2(caseIds.contains(rule.id), qPrintable("no case for shipped rule " + rule.id));
  }
  QCOMPARE(cases.size(), rules.size());

  QHash<QString, QDateTime> playedById;
  for (const auto &entry : cases) {
    playedById.insert(entry.item.id, entry.lastPlayed);
  }
  for (const auto &entry : cases) {
    const WatchlistRule *rule = nullptr;
    for (const auto &candidate : rules) {
      if (candidate.id == entry.rule) {
        rule = &candidate;
        break;
      }
    }
    QVERIFY2(rule != nullptr, qPrintable(entry.rule));
    QVERIFY2(rule->matches(entry.item, entry.lastPlayed),
             qPrintable("case does not satisfy " + entry.rule));

    // The winner is the first matching rule: this is what the user sees.
    const WatchlistRule *winner = nullptr;
    for (const auto &candidate : rules) {
      if (candidate.matches(entry.item, entry.lastPlayed)) {
        winner = &candidate;
        break;
      }
    }
    QVERIFY(winner != nullptr);
    // Every shipped rule must be reachable: an earlier rule that swallows its
    // items would keep it from ever showing, which is how the playback-history
    // backlog rule used to be dead.
    QVERIFY2(winner->id == entry.rule,
             qPrintable(QStringLiteral("%1: winner is %2").arg(entry.rule, winner->id)));

    const auto result = engine.evaluate(entry.item, entry.lastPlayed);
    QCOMPARE(result.badgeText, winner->formatBadge(entry.item, entry.lastPlayed));
    QCOMPARE(result.subtitle, winner->formatSubtitle(entry.item, entry.lastPlayed));

    // Every condition must be load-bearing. Breaking exactly one has to drop
    // the rule, otherwise a condition that no longer reads what it claims is
    // silently invisible.
    for (const auto &condition : rule->conditions) {
      MediaItem broken = entry.item;
      QDateTime brokenPlayed = entry.lastPlayed;
      QVERIFY2(breakCondition(broken, brokenPlayed, condition),
               qPrintable(QStringLiteral("%1: cannot falsify %2 %3")
                              .arg(entry.rule, condition.field, condition.op)));
      QVERIFY2(!condition.evaluate(broken, brokenPlayed),
               qPrintable(QStringLiteral("%1: %2 %3 still holds after falsifying it")
                              .arg(entry.rule, condition.field, condition.op)));
      QVERIFY2(!rule->matches(broken, brokenPlayed),
               qPrintable(QStringLiteral("%1 still matches with %2 %3 broken")
                              .arg(entry.rule, condition.field, condition.op)));
    }
  }
}

/// Shelving a show says "do not chase this", not "I stopped watching": the
/// user can still have finished what was out when they marked it. The shelf
/// NEW SEASON rule used to require `is_watched == false`, so exactly those
/// shows fell through to the general rule and left the shelf lane.
void RulesTest::testShelvedShowWithAiredNewSeasonKeepsItsShelfBadge() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QDate today = QDateTime::currentDateTimeUtc().date();
  MediaItem show = makeShow("tt_shelved_finished", "Shelved And Finished", 4, 5);
  show.tags = {QStringLiteral("meh")};
  // A completion mark from when season 4 was the newest: season 5 is known
  // and aired since, so the counters (not the stale mark) decide it is open.
  show.completedAt = QDateTime::currentDateTimeUtc().addDays(-20);
  show.progressUpdatedAt = show.completedAt;
  show.lastAirDate = today.addDays(-1).toString(Qt::ISODate);
  QVERIFY(!show.isWatched());
  QVERIFY(show.hasSeasonAiredAfterMark());

  const auto result = engine.evaluate(show);
  QCOMPARE(result.badgeText, QStringLiteral("NEW SEASON"));
  // Priority 5 is the shelf lane: the row stays shelved, it does not climb to
  // the top of the list next to shows the user is actually chasing.
  QCOMPARE(result.priority, 5);
  QVERIFY(result.subtitle.startsWith(QStringLiteral("Shelved")));
}

/// The bug this guards: an item marked watched at season 3 carried a
/// completedAt from that mark, and once the provider knew season 4 existed it
/// still read as "Up to date" because the timestamp won over the counters.
void RulesTest::testKnownNewerSeasonOutranksAStaleCompletionMark() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  // Example Series K S03 marked watched while the app already knows four seasons.
  MediaItem show = makeShow("tt9000005", "Example Series K", 3, 4);
  show.lastAirDate = QStringLiteral("2025-12-31");
  show.completedAt = QDateTime(QDate(2026, 11, 12), QTime(9, 10, 44), QTimeZone::UTC);
  show.progressUpdatedAt = show.completedAt;

  QVERIFY(!show.isCompleted());
  QVERIFY(!show.isWatched());
  // Season 4 was already out when the mark was made, so it is a backlog season
  // to catch up on, not a NEW SEASON alert.
  QCOMPARE(show.priority(), 3);
  QVERIFY(!show.hasNewSeason());

  const auto result = engine.evaluate(show);
  QVERIFY(result.priority != 4);
  QVERIFY(result.subtitle != QStringLiteral("Up to date"));

  // The same values as they arrive from the daemon: the completion mark is
  // still in the payload, but the counters say three of four seasons watched.
  const QJsonObject payload = QJsonDocument::fromJson(R"JSON({
    "id": "tt9000005",
    "type": "tv",
    "title": "Example Series K",
    "progress": 3,
    "total_units": 4,
    "unit_name": "Season",
    "last_air_date": "2025-12-31",
    "completed_at": "2026-11-12T09:10:44Z",
    "progress_updated_at": "2026-11-12T09:10:44Z",
    "status": "Ended"
  })JSON")
                            .object();
  const MediaItem loaded = MediaItem::fromJsonObject(payload);
  QCOMPARE(loaded.progress.value_or(0), 3u);
  QCOMPARE(loaded.totalUnits.value_or(0), 4u);
  QVERIFY(loaded.completedAt.isValid());
  QVERIFY(!loaded.isCompleted());
  QVERIFY(engine.evaluate(loaded).subtitle != QStringLiteral("Up to date"));

  // Where the counters really are complete the same mark still completes it.
  show.progress = 4;
  QVERIFY(show.isCompleted());
  show.progress = 3;

  // Non-video media keep an explicit completion: a page/chapter counter below
  // the total can be a deliberate "finished" (skipped pages, unknown total).
  MediaItem manga = makeMediaItem("al:manga:1", QStringLiteral("manga"), "Title");
  manga.progress = 100;
  manga.totalUnits = 400;
  manga.completedAt = QDateTime::currentDateTimeUtc();
  QVERIFY(manga.isCompleted());

  // A movie finished without a progress counter stays completed too.
  MediaItem movie = makeMediaItem("tt_movie", QStringLiteral("movie"), "A Movie");
  movie.completedAt = QDateTime::currentDateTimeUtc();
  QVERIFY(movie.isCompleted());
}

void RulesTest::testShippedAiringRulesMatchOnlyTheOngoingSeason() {
  // The AIRING rules live in the shipped rules file, so the test reads the
  // checked-in snapshot rather than restating it: a rule that stops saying what
  // it means fails here. The live config is user-editable, so it cannot be the
  // fixture.
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");

  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });
  // Playback timestamps are supplied per evaluation.
  const auto played = [](const MediaItem &show) {
    return show.id.startsWith(QStringLiteral("tt_weekly"))
               ? QDateTime::currentDateTimeUtc().addDays(-2)
               : QDateTime();
  };
  const auto evaluate = [&engine, &played](const MediaItem &show) {
    return engine.evaluate(show, played(show));
  };

  const QDate today = QDateTime::currentDateTimeUtc().date();
  const QString airing = QStringLiteral("AIRING");
  const auto anime = [](const QString &id, quint32 watched, quint32 latest) {
    MediaItem show = makeShow(id, QStringLiteral("Airing Anime"), watched, latest);
    show.tags = {QStringLiteral("ANIME")};
    // Only a season AniList is actually releasing carries this status; the
    // watch order check writes it, TVMaze's coarse "Running" does not.
    show.status = QStringLiteral("Airing");
    return show;
  };

  // The ongoing season is the one this viewer is on, pending it (one behind)
  // or watching it (caught up): that is what AIRING names.
  MediaItem pending = anime(QStringLiteral("tt_pending_season"), 1, 2);
  QCOMPARE(evaluate(pending).badgeText, airing);
  QCOMPARE(evaluate(pending).priority, 0);
  MediaItem caughtUp = anime(QStringLiteral("tt_watching_season"), 2, 2);
  QCOMPARE(evaluate(caughtUp).badgeText, airing);

  // A season airing right now is not something this viewer is watching: a
  // title that was never started shows no AIRING badge.
  MediaItem neverStarted = anime(QStringLiteral("tt_never_started"), 0, 1);
  QVERIFY(evaluate(neverStarted).badgeText != airing);

  // A franchise between seasons is "Running" on the providers even though no
  // episode airs: caught up is not airing.
  MediaItem betweenSeasons = anime(QStringLiteral("tt_between_seasons"), 2, 2);
  betweenSeasons.status = QStringLiteral("Running");
  QVERIFY(evaluate(betweenSeasons).badgeText != airing);

  // Two seasons behind is not being on the ongoing season.
  MediaItem behind = anime(QStringLiteral("tt_two_behind"), 1, 3);
  QVERIFY(evaluate(behind).badgeText != airing);
  // An ended anime is not airing, however caught up it is.
  MediaItem ended = anime(QStringLiteral("tt_ended_anime"), 2, 2);
  ended.status = QStringLiteral("Ended");
  QVERIFY(evaluate(ended).badgeText != airing);
  // A shelved airing anime keeps its shelf badge.
  MediaItem shelved = anime(QStringLiteral("tt_shelved_anime"), 1, 2);
  shelved.tags = {QStringLiteral("ANIME"), QStringLiteral("meh")};
  QVERIFY(evaluate(shelved).badgeText != airing);

  // A show in progress whose next IMDb episode lands inside the window airs ...
  MediaItem weekly = makeShow(QStringLiteral("tt_weekly_show"), QStringLiteral("Weekly Show"), 1, 2,
                              today.addDays(30).toString(Qt::ISODate));
  QCOMPARE(evaluate(weekly).badgeText, airing);
  QCOMPARE(evaluate(weekly).subtitle,
           QStringLiteral("Airing  •  Next ") +
               today.addDays(30).toString(QStringLiteral("dd/MM/yyyy")));
  // ... while one further out than 180 days does not.
  MediaItem farOff = makeShow(QStringLiteral("tt_weekly_far_off"), QStringLiteral("Far Off Show"),
                              1, 2, today.addDays(200).toString(Qt::ISODate));
  QVERIFY(evaluate(farOff).badgeText != airing);
  // A backlog show keeps the backlog badge even when its release is close.
  MediaItem backlogged =
      makeShow(QStringLiteral("tt_weekly_backlog"), QStringLiteral("Backlog Show"), 1, 2,
               today.addDays(30).toString(Qt::ISODate));
  backlogged.isBacklog = true;
  QVERIFY(evaluate(backlogged).badgeText != airing);
  // A finished show says nothing about airing episodes.
  MediaItem finished =
      makeShow(QStringLiteral("tt_weekly_finished"), QStringLiteral("Finished Show"), 2, 2,
               today.addDays(30).toString(Qt::ISODate));
  QVERIFY(evaluate(finished).badgeText != airing);

  // A show airing weekly while the viewer is still working through older
  // seasons is WATCHING: the newest episodes are not what they are watching,
  // however close they are. Only the season right after the watched mark is
  // the ongoing one, and marking the latest season watched ends AIRING.
  MediaItem olderSeasons =
      makeShow(QStringLiteral("tt_weekly_older_seasons"), QStringLiteral("Older Seasons"), 2, 5,
               today.addDays(7).toString(Qt::ISODate));
  QCOMPARE(evaluate(olderSeasons).badgeText, QStringLiteral("WATCHING"));
  QCOMPARE(evaluate(olderSeasons).priority, 1);
  MediaItem oneBehind =
      makeShow(QStringLiteral("tt_weekly_one_behind"), QStringLiteral("One Behind"), 4, 5,
               today.addDays(7).toString(Qt::ISODate));
  QCOMPARE(evaluate(oneBehind).badgeText, airing);
}

/// An anime whose latest episode aired after the watched mark is still AIRING
/// while playback history is on that same season: NEW SEASON is for a season
/// the user has not started. Example Series A S02E06 used to flip to NEW
/// SEASON the day after each weekly episode aired, even though the viewer was
/// watching that season, because only the dates were considered.
void RulesTest::testOngoingSeasonPlaybackIsNotANewSeason() {
  const QList<WatchlistRule> rules = loadShippedRules();
  QVERIFY2(!rules.isEmpty(), "fixtures/watchlist_rules.json is missing or invalid");
  RuleEngine &engine = RuleEngine::instance();
  engine.setRules(rules);
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QString latestEpisode =
      QStringLiteral("/media/example/The.Ramparts.of.Ice.S02E06.1080p.mkv");

  MediaItem show = makeShow(QStringLiteral("tt39123061"), QStringLiteral("Example Series A"),
                            1, 2);
  show.tags = {QStringLiteral("DRAMA"), QStringLiteral("ANIME"), QStringLiteral("ROMANCE")};
  show.status = QStringLiteral("Airing");
  show.progressUpdatedAt = now.addDays(-8);
  show.lastWatchedAt = now.addDays(-8);
  show.lastAirDate = now.date().addDays(-1).toString(Qt::ISODate);
  show.lastWatchedPath = latestEpisode;

  QVERIFY(show.hasSeasonAiredAfterMark());
  QVERIFY(show.isWatchingLatestSeason());
  const auto airing = engine.evaluate(show);
  QCOMPARE(airing.badgeText, QStringLiteral("AIRING"));
  QCOMPARE(airing.priority, 0);

  // Playback on an older season keeps the alert: that season has not been
  // started, so the same dates are genuinely a new season.
  MediaItem notStarted = show;
  notStarted.id = QStringLiteral("tt_new_season_not_started");
  notStarted.lastWatchedPath =
      QStringLiteral("/media/example/The.Ramparts.of.Ice.S01E07.1080p.mkv");
  QVERIFY(!notStarted.isWatchingLatestSeason());
  QCOMPARE(engine.evaluate(notStarted).badgeText, QStringLiteral("NEW SEASON"));
}

static MediaItem conditionFixture() {
  MediaItem show;
  show.title = "Example Series B";
  show.type = QStringLiteral("tv");
  show.progress = 2;
  show.totalUnits = 5;
  show.status = "Ended";
  show.tags = {"DRAMA", "FANTASY"};
  show.localPath = "/media/tv/got";
  show.lastWatchedPath = "/media/tv/got/Game.of.Thrones.S05E03.1080p.mkv";
  return show;
}

void RulesTest::testConditionEvaluators_data() {
  QTest::addColumn<QString>("field");
  QTest::addColumn<QString>("op");
  QTest::addColumn<QVariant>("value");
  QTest::addColumn<bool>("expected");

  const auto add = [](const char *name, const char *field, const char *op, const QVariant &value,
                      bool expected) {
    QTest::newRow(name) << QString::fromLatin1(field) << QString::fromLatin1(op) << value
                        << expected;
  };

  add("movie-equals-false", "is_movie", "equals", false, true);
  add("movie-equals-true", "is_movie", "equals", true, false);
  add("movie-not-equals", "is_movie", "not_equals", true, true);
  add("movie-not-equals-symbol", "is_movie", "!=", true, true);
  add("tba-is-not-a-release-date", "has_upcoming_release", "equals", false, true);
  add("backlog-equals-false", "is_backlog", "equals", false, true);
  add("backlog-not-equals", "is_backlog", "not_equals", true, true);
  add("ignored-equals-false", "is_ignored", "equals", false, true);
  add("deleted-equals-false", "is_deleted", "equals", false, true);
  add("local-media", "has_local_media", "equals", true, true);
  add("local-media-missing", "has_local_media", "equals", false, false);
  add("track-next-season-off", "track_next_season", "equals", false, true);
  add("tracked-season-not-aired", "has_tracked_season_aired", "equals", true, false);
  add("tracked-season-not-aired-symbol", "has_tracked_season_aired", "!=", true, true);
  add("watching-latest-season", "is_watching_latest_season", "equals", true, true);
  add("watching-latest-season-not", "is_watching_latest_season", "equals", false, false);

  add("watched-equals", "watched_seasons", "equals", 2, true);
  add("watched-equals-symbol", "watched_seasons", "==", 2, true);
  add("watched-greater", "watched_seasons", "greater_than", 1, true);
  add("watched-greater-symbol", "watched_seasons", ">", 1, true);
  add("watched-greater-equals", "watched_seasons", "greater_equals", 2, true);
  add("watched-greater-equals-symbol", "watched_seasons", ">=", 2, true);
  add("watched-less", "watched_seasons", "less_than", 3, true);
  add("watched-less-symbol", "watched_seasons", "<", 3, true);
  add("watched-less-equals", "watched_seasons", "less_equals", 2, true);
  add("watched-less-equals-symbol", "watched_seasons", "<=", 2, true);
  add("watched-not-equals", "watched_seasons", "not_equals", 0, true);
  add("latest-equals", "latest_seasons", "equals", 5, true);
  add("behind-equals", "seasons_behind", "equals", 3, true);
  add("behind-greater", "seasons_behind", "greater_than", 2, true);
  add("behind-less", "seasons_behind", "less_than", 2, false);

  // No scheduled release: the sentinel keeps "within N days" rules from matching.
  add("days-until-release-none", "days_until_next_release", "greater_than", 365, true);
  add("days-until-release-window", "days_until_next_release", "less_equals", 180, false);

  add("status-equals", "status", "equals", QStringLiteral("Ended"), true);
  add("status-equals-case-insensitive", "status", "equals", QStringLiteral("ended"), true);
  add("status-not-equals", "status", "not_equals", QStringLiteral("Running"), true);
  add("status-contains", "status", "contains", QStringLiteral("End"), true);
  add("status-not-contains", "status", "not_contains", QStringLiteral("End"), false);

  add("tags-contains", "tags", "contains", QStringLiteral("FANTASY"), true);
  add("tags-contains-case-insensitive", "tags", "contains", QStringLiteral("fantasy"), true);
  add("tags-contains-missing", "tags", "contains", QStringLiteral("COMEDY"), false);
  add("tags-not-contains", "tags", "not_contains", QStringLiteral("COMEDY"), true);
}

void RulesTest::testConditionEvaluators() {
  QFETCH(QString, field);
  QFETCH(QString, op);
  QFETCH(QVariant, value);
  QFETCH(bool, expected);

  const RuleCondition condition{field, op, QJsonValue::fromVariant(value)};
  QCOMPARE(condition.evaluate(conditionFixture()), expected);
}

void RulesTest::testConditionEvaluationEdgeCases() {
  MediaItem emptyShow;
  QVERIFY((RuleCondition{"seasons_behind", "equals", 0}).evaluate(emptyShow));

  // watched(4) > total(2) desync: seasons_behind clamps to 0, never negative
  MediaItem desyncShow;
  desyncShow.progress = 4;
  desyncShow.totalUnits = 2;
  QVERIFY((RuleCondition{"seasons_behind", "equals", 0}).evaluate(desyncShow));

  QVERIFY(!(RuleCondition{"non_existent_field", "equals", 123}).evaluate(desyncShow));
}

void RulesTest::testRuleSchemaConditionCoverage() {
  MediaItem show;
  show.id = "tt4500001";
  show.type = "tv";
  show.title = "Schema Show";
  show.creator = "Creator";
  show.status = "Running";
  show.progress = 1;
  show.totalUnits = 5;
  show.nextReleaseDate = QDateTime::currentDateTimeUtc().date().addDays(10).toString(Qt::ISODate);
  show.lastAirDate = "2025-01-02";
  show.premiereStartedSeason = 2;
  show.trackNextSeason = true;
  show.localPath = "/tmp/media";
  show.tags = {"DRAMA"};
  const QDateTime now = QDateTime::currentDateTimeUtc();
  const QDateTime played = now.addDays(-2);

  QVERIFY(!RuleSchema::fields().isEmpty());
  for (const auto &spec : RuleSchema::fields()) {
    QVERIFY2(RuleSchema::field(spec.name) == &spec, qPrintable(spec.name));

    // Evaluate each field through the schema's own reader: a field registered
    // but not wired into the evaluator fails here instead of silently never
    // matching.
    const QVariant raw = spec.read(show, played, now);
    QString op = QStringLiteral("equals");
    QJsonValue expected;
    switch (spec.type) {
    case RuleSchema::FieldType::Boolean:
      expected = raw.toBool();
      break;
    case RuleSchema::FieldType::Integer:
      expected = raw.toInt();
      break;
    case RuleSchema::FieldType::Text:
      expected = raw.toString();
      break;
    case RuleSchema::FieldType::Tags:
      op = QStringLiteral("contains");
      expected = raw.toStringList().value(0);
      break;
    }
    const RuleCondition condition{spec.name, op, expected};
    QVERIFY2(condition.evaluate(show, played), qPrintable(spec.name));

    // Every operator the builder offers for this field must agree with the
    // field's own value on its boundary: equals/contains and the inclusive
    // comparisons match, the other direction does not. An operator that is
    // dropped or swapped in the evaluator fails for every field using it.
    for (const QString &operatorName : RuleSchema::operatorNamesFor(spec.name)) {
      const RuleSchema::OperatorSpec *operatorSpec = RuleSchema::op(operatorName);
      QVERIFY2(operatorSpec != nullptr, qPrintable(operatorName));
      QJsonValue operatorValue;
      switch (spec.type) {
      case RuleSchema::FieldType::Boolean:
        operatorValue = raw.toBool();
        break;
      case RuleSchema::FieldType::Integer:
        operatorValue = raw.toInt();
        break;
      case RuleSchema::FieldType::Text:
        operatorValue = raw.toString();
        break;
      case RuleSchema::FieldType::Tags:
        operatorValue = raw.toStringList().value(0);
        break;
      }
      bool expectedMatch = true;
      switch (operatorSpec->op) {
      case RuleSchema::Operator::NotEquals:
      case RuleSchema::Operator::NotContains:
      case RuleSchema::Operator::GreaterThan:
      case RuleSchema::Operator::LessThan:
        expectedMatch = false;
        break;
      default:
        break;
      }
      const RuleCondition operatorCondition{spec.name, operatorName, operatorValue};
      QVERIFY2(operatorCondition.evaluate(show, played) == expectedMatch,
               qPrintable(QStringLiteral("%1 %2").arg(spec.name, operatorName)));
    }
  }
}

void RulesTest::testRuleSchemaPlaceholders() {
  MediaItem show;
  show.id = "tt4500002";
  show.type = "tv";
  show.title = "Placeholder Show";
  show.creator = "Creator";
  show.status = "Running";
  show.progress = 2;
  show.totalUnits = 5;
  show.unitName = "Season";
  show.nextReleaseDate = CommonUi::Dates::today().addDays(3).toString(Qt::ISODate);
  show.lastAirDate = "2025-01-02";
  show.premiereStartedSeason = 2;
  show.notes = "Notes";
  show.synopsis = "Synopsis";
  const QDateTime played = QDateTime::currentDateTimeUtc().addDays(-2);

  QVERIFY(!RuleSchema::placeholders().isEmpty());
  for (const auto &spec : RuleSchema::placeholders()) {
    QVERIFY2(RuleSchema::placeholder(spec.token) == &spec, qPrintable(spec.token));
    WatchlistRule rule;
    rule.subtitleTemplate = QStringLiteral("[%1]").arg(spec.token);
    const QString expanded = rule.formatSubtitle(show, played);
    QVERIFY2(expanded != rule.subtitleTemplate, qPrintable(spec.token));
    QVERIFY2(expanded.startsWith('[') && expanded.endsWith(']'), qPrintable(expanded));
  }

  WatchlistRule typo;
  typo.name = "Typo";
  typo.subtitleTemplate = "Watched {watched} in {titel}";
  QVERIFY(!RuleEngine::validateRule(typo).isEmpty());

  WatchlistRule numericLiteral;
  numericLiteral.name = "Literal braces";
  numericLiteral.subtitleTemplate = "Season {1}";
  QVERIFY(RuleEngine::validateRule(numericLiteral).isEmpty());
}

void RulesTest::testDefaultRulesUseSchema() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  const auto rules = engine.rules();
  QVERIFY(!rules.isEmpty());
  for (const auto &rule : rules) {
    QVERIFY2(RuleEngine::validateRule(rule).isEmpty(),
             qPrintable(rule.name + ": " + RuleEngine::validateRule(rule)));
    for (const auto &condition : rule.conditions) {
      const RuleSchema::FieldSpec *spec = RuleSchema::field(condition.field);
      QVERIFY2(spec != nullptr, qPrintable(condition.field));
      QVERIFY2(RuleSchema::operatorApplies(spec->type, condition.op),
               qPrintable(condition.field + "/" + condition.op));
    }
  }
}

void RulesTest::testRuleBuilderPreservesEveryCondition() {
  RuleEngine &engine = RuleEngine::instance();

  WatchlistRule rule;
  rule.id = "schema_all_fields";
  rule.name = "Every schema field";
  rule.priority = 0;
  for (const auto &spec : RuleSchema::fields()) {
    RuleCondition condition;
    condition.field = spec.name;
    condition.op = RuleSchema::operatorNamesFor(spec.name).value(0);
    switch (spec.type) {
    case RuleSchema::FieldType::Boolean:
      condition.value = true;
      break;
    case RuleSchema::FieldType::Integer:
      condition.value = 1;
      break;
    case RuleSchema::FieldType::Text:
      condition.value = "tv";
      break;
    case RuleSchema::FieldType::Tags:
      condition.value = "DRAMA";
      break;
    }
    rule.conditions.append(condition);
  }

  engine.setRules({rule});
  const QList<WatchlistRule> before = engine.rules();

  // Loading the rule into the builder must not rewrite any combo-backed
  // condition (the is_reading/is_in_progress regression), and saving it back
  // must be byte-for-byte equivalent.
  RuleBuilderWidget widget;
  if (auto *preview = widget.findChild<QListView *>(QStringLiteral("ruleBuilderPreviewCard"))) {
    QVERIFY(preview->model());
    installModelTester(preview->model(), &widget);
  }
  QVERIFY2(widget.isValid(), qPrintable(widget.validationError()));
  QVERIFY(widget.saveChanges());
  QVERIFY(engine.rules() == before);

  engine.resetToDefaults();
}

void RulesTest::testRuleBuilderKeepsNegativePriority() {
  RuleEngine &engine = RuleEngine::instance();
  WatchlistRule rule;
  rule.id = "negative_priority";
  rule.name = "Pinned above every tier";
  rule.priority = -5;
  rule.conditions = {{"is_watched", "equals", false}};
  engine.setRules({rule});
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  auto *spin = widget.findChild<QSpinBox *>(QStringLiteral("ruleBuilderPriority"));
  QVERIFY(spin);
  // Opening the rule must show its tier as written: a clamped spin box rewrote
  // a negative priority to 0 and re-sorted the rule the moment it was viewed.
  QCOMPARE(spin->value(), -5);

  QVERIFY(widget.saveChanges());
  QCOMPARE(engine.rules().size(), 1);
  QCOMPARE(engine.rules().first().priority, -5);
}

void RulesTest::testRuleBuilderFieldOrderAndValueEditors() {
  RuleEngine &engine = RuleEngine::instance();
  WatchlistRule rule;
  rule.id = "editor_types";
  rule.name = "Editor types";
  rule.priority = 4;
  rule.conditions = {{"is_watched", "equals", true},
                     {"watched_seasons", "greater_equals", 2},
                     {"type", "equals", QStringLiteral("tv")}};
  engine.setRules({rule});
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  auto *table = widget.findChild<QTableWidget *>();
  QVERIFY(table);
  QCOMPARE(table->rowCount(), 3);

  // Field and Operator are dropdown cells painted by the shared delegate: the
  // closed cell is plain text, and the editor is created on demand.
  auto *fieldItem = table->item(0, 0);
  QVERIFY(fieldItem);
  QCOMPARE(fieldItem->text(), QStringLiteral("is_watched"));
  QVERIFY(qobject_cast<CommonUi::ComboBoxDelegate *>(table->itemDelegateForColumn(0)));
  QVERIFY(qobject_cast<CommonUi::ComboBoxDelegate *>(table->itemDelegateForColumn(1)));

  auto *boolCheck = qobject_cast<QCheckBox *>(table->cellWidget(0, 2));
  QVERIFY(boolCheck);
  QVERIFY(boolCheck->isChecked());
  auto *numberEdit = qobject_cast<QLineEdit *>(table->cellWidget(1, 2));
  QVERIFY(numberEdit);
  QCOMPARE(numberEdit->text(), QStringLiteral("2"));
  QVERIFY(qobject_cast<QLineEdit *>(table->cellWidget(2, 2)));

  fieldItem->setText(QStringLiteral("watched_seasons"));
  QApplication::processEvents();
  QVERIFY(qobject_cast<QLineEdit *>(table->cellWidget(0, 2)));

  table->item(0, 0)->setText(QStringLiteral("is_watched"));
  QApplication::processEvents();
  auto *roundTripCheck = qobject_cast<QCheckBox *>(table->cellWidget(0, 2));
  QVERIFY(roundTripCheck);

  roundTripCheck->setChecked(false);
  QVERIFY(widget.saveChanges());
  const WatchlistRule saved = engine.rules().value(0);
  QCOMPARE(saved.conditions.value(0).field, QStringLiteral("is_watched"));
  QVERIFY(!saved.conditions.value(0).value.toBool());
}

void RulesTest::testRuleBuilderConditionsHoverDoesNotEdit() {
  RuleEngine &engine = RuleEngine::instance();
  WatchlistRule rule;
  rule.id = "hover_edit_guard";
  rule.name = "Hover edit guard";
  rule.priority = 4;
  rule.conditions = {{"type", "equals", QStringLiteral("tv")},
                     {"is_watched", "equals", true}};
  engine.setRules({rule});
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  widget.resize(900, 600);
  widget.show();
  QVERIFY(QTest::qWaitForWindowExposed(&widget));

  auto *table = widget.findChild<QTableWidget *>();
  QVERIFY(table);
  QCOMPARE(table->rowCount(), 2);
  QVERIFY2(table->editTriggers() == QAbstractItemView::NoEditTriggers,
           "the rules table must not keep Qt's default edit triggers");

  // Field and Operator are editable item cells painted by ComboBoxDelegate;
  // Value holds persistent cell widgets.
  auto *valueEdit = qobject_cast<QLineEdit *>(table->cellWidget(0, 2));
  QVERIFY(valueEdit);
  auto *valueCheck = qobject_cast<QCheckBox *>(table->cellWidget(1, 2));
  QVERIFY(valueCheck);
  valueEdit->setFocus();
  valueEdit->setCursorPosition(1);
  QCOMPARE(valueEdit->cursorPosition(), 1);

  const auto hoverWidget = [](QWidget *widget, const QPoint &position) {
    QMouseEvent move(QEvent::MouseMove, QPointF(position),
                     QPointF(widget->mapToGlobal(position)), Qt::NoButton,
                     Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &move);
  };

  // Hovering over editable cells only shows the pointing hand; no editor is
  // created and the persistent value editors are left untouched.
  for (int column : {0, 1}) {
    const QPoint cell = table->visualRect(table->model()->index(0, column)).center();
    hoverWidget(table->viewport(), cell);
    QCoreApplication::processEvents();
    QCOMPARE(table->viewport()->cursor().shape(), Qt::PointingHandCursor);
    QVERIFY2(!table->viewport()->findChild<QComboBox *>(),
             "hovering an editable cell opened a combo editor");
    QCOMPARE(table->cellWidget(0, 2), valueEdit);
    QCOMPARE(table->cellWidget(1, 2), valueCheck);
    QCOMPARE(valueEdit->cursorPosition(), 1);
    QVERIFY(!valueEdit->hasSelectedText());
  }

  hoverWidget(valueEdit, valueEdit->rect().center());
  QCoreApplication::processEvents();
  QCOMPARE(table->cellWidget(0, 2), valueEdit);
  QCOMPARE(valueEdit->cursorPosition(), 1);

  // Typing while the table has focus must not fall through to Qt's own
  // AnyKeyPressed trigger and open an editor that owns the text cursor.
  table->setCurrentCell(0, 0);
  QTest::keyClick(table, Qt::Key_A);
  QCoreApplication::processEvents();
  QVERIFY2(!table->viewport()->findChild<QComboBox *>(),
           "typing in the rules table opened a combo editor by default");
  QCOMPARE(table->cellWidget(0, 2), valueEdit);
  QCOMPARE(valueEdit->cursorPosition(), 1);

  // Leave the value editor before the widget is destroyed; closing a top-level
  // widget from its destructor would emit editingFinished too late for the
  // builder's member state.
  valueEdit->clearFocus();
  QCoreApplication::processEvents();
}

void RulesTest::testRuleBuilderResizableTableAndPrecedenceDrag() {
  RuleEngine &engine = RuleEngine::instance();
  WatchlistRule first;
  first.id = "drag_first";
  first.name = "First";
  first.priority = 1;
  first.conditions = {{"type", "equals", QStringLiteral("tv")}};
  WatchlistRule second = first;
  second.id = "drag_second";
  second.name = "Second";
  second.priority = 2;
  WatchlistRule third = first;
  third.id = "drag_third";
  third.name = "Third";
  third.priority = 3;
  engine.setRules({first, second, third});
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  auto *list = widget.findChild<QListWidget *>();
  QVERIFY(list);

  QListWidgetItem *moved = list->takeItem(0);
  QVERIFY(moved);
  list->insertItem(2, moved);
  // The drop handler reads the order the list now has; a synthetic drop event
  // is not delivered by Qt outside a real drag, so invoke the handler directly.
  QVERIFY(QMetaObject::invokeMethod(&widget, "syncRuleOrderFromList"));
  QCOMPARE(list->item(0)->text(), QStringLiteral("1. Second (Pri 2)"));
  QCOMPARE(list->item(2)->text(), QStringLiteral("3. First (Pri 1)"));
  QVERIFY(widget.canUndo());

  widget.undo();
  QCOMPARE(list->item(0)->text(), QStringLiteral("1. First (Pri 1)"));
  QCOMPARE(list->item(2)->text(), QStringLiteral("3. Third (Pri 3)"));
}

void RulesTest::testRuleBuilderDiffPreview() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  if (auto *preview = widget.findChild<QListView *>(QStringLiteral("ruleBuilderPreviewCard"))) {
    QVERIFY(preview->model());
    installModelTester(preview->model(), &widget);
  }
  QVERIFY2(widget.pendingChangesDiff().isEmpty(), qPrintable(widget.pendingChangesDiff()));

  const QString firstRuleName = engine.rules().value(0).name;
  QLineEdit *subtitle = widget.subtitleTemplateEdit();
  QVERIFY(subtitle);
  subtitle->setText(subtitle->text() + QStringLiteral(" [edited]"));
  QApplication::processEvents();

  const QString diff = widget.pendingChangesDiff();
  QVERIFY2(diff.contains(firstRuleName), qPrintable(diff));
  QVERIFY2(diff.contains(QStringLiteral("subtitle_template")), qPrintable(diff));
  QVERIFY2(diff.contains(QStringLiteral("[edited]")), qPrintable(diff));
  // Only the edited rule is named; untouched rules must not pad the review.
  QCOMPARE(diff.count(QStringLiteral("~ Rule")), 1);

  // Saving moves the baseline, so the same state no longer reads as a change.
  QVERIFY(widget.saveChanges());
  QVERIFY2(widget.pendingChangesDiff().isEmpty(), qPrintable(widget.pendingChangesDiff()));

  // A removed condition is reported as a removal, not as every later
  // condition shifting.
  QVERIFY(engine.rules().value(0).conditions.size() > 0);
  widget.onDeleteCondition(0);
  const QString conditionDiff = widget.pendingChangesDiff();
  QVERIFY2(conditionDiff.contains(QStringLiteral("- condition:")), qPrintable(conditionDiff));
  QVERIFY2(!conditionDiff.contains(QStringLiteral("+ condition:")), qPrintable(conditionDiff));

  // A new rule is shown in full, not just by name.
  widget.onAddRule();
  const QString addedDiff = widget.pendingChangesDiff();
  QVERIFY2(addedDiff.contains(QStringLiteral("+ Added rule \"Custom Rule\"")),
           qPrintable(addedDiff));
  QVERIFY2(addedDiff.contains(QStringLiteral("subtitle_template:")), qPrintable(addedDiff));
}

void RulesTest::testApplyAndSaveReviewDialog_data() {
  QTest::addColumn<bool>("acceptReview");
  QTest::addColumn<QString>("marker");
  QTest::newRow("accept") << true << QStringLiteral("[reviewed]");
  QTest::newRow("cancel") << false << QStringLiteral("[discarded]");
}

void RulesTest::testApplyAndSaveReviewDialog() {
  QFETCH(bool, acceptReview);
  QFETCH(QString, marker);

  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });
  const QString savedSubtitle = engine.rules().value(0).subtitleTemplate;

  RuleBuilderDialog dialog;
  auto *builder = dialog.findChild<RuleBuilderWidget *>();
  QVERIFY(builder);
  auto *saveBtn = dialog.findChild<QPushButton *>(QStringLiteral("ruleBuilderSaveButton"));
  QVERIFY(saveBtn);

  QLineEdit *subtitle = builder->subtitleTemplateEdit();
  QVERIFY(subtitle);
  subtitle->setText(subtitle->text() + QLatin1Char(' ') + marker);

  QString shownDiff;
  bool reviewFound = false;
  bool diffColourized = false;
  // Fail the test instead of blocking forever if the review never appears.
  QTimer watchdog;
  watchdog.setSingleShot(true);
  connect(&watchdog, &QTimer::timeout, this, []() {
    if (QWidget *modal = QApplication::activeModalWidget()) {
      modal->close();
    }
  });
  watchdog.start(5000);
  QTimer::singleShot(0, [&]() {
    auto *review = qobject_cast<RuleChangesDialog *>(QApplication::activeModalWidget());
    if (!review) {
      return;
    }
    reviewFound = true;
    if (auto *view = review->findChild<QPlainTextEdit *>(QStringLiteral("ruleChangesDiff"))) {
      shownDiff = view->toPlainText();
      QVERIFY(view->isReadOnly());
      diffColourized = view->document()->findChild<QSyntaxHighlighter *>() != nullptr;
    }
    if (acceptReview) {
      review->accept();
    } else {
      review->reject();
    }
  });

  saveBtn->click();

  QVERIFY(reviewFound);
  QVERIFY2(shownDiff.contains(QStringLiteral("subtitle_template")), qPrintable(shownDiff));
  QVERIFY2(shownDiff.contains(marker), qPrintable(shownDiff));
  QVERIFY(diffColourized);
  QCOMPARE(dialog.result(), static_cast<int>(acceptReview ? QDialog::Accepted : QDialog::Rejected));
  QCOMPARE(engine.rules().value(0).subtitleTemplate.contains(marker), acceptReview);
  if (!acceptReview) {
    QCOMPARE(engine.rules().value(0).subtitleTemplate, savedSubtitle);
  }
}

void RulesTest::testPlaybackHistoryConditions() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  MediaItem show;
  show.id = "tt_mid";
  show.title = "Mid Season One";
  show.type = QStringLiteral("tv");
  show.progress = 0;
  show.totalUnits = 1;
  const QDateTime twoDaysAgo = QDateTime::currentDateTimeUtc().addDays(-2);

  QVERIFY((RuleCondition{"has_playback_history", "equals", true}).evaluate(show, twoDaysAgo));
  QVERIFY(!(RuleCondition{"has_playback_history", "equals", false}).evaluate(show, twoDaysAgo));
  QVERIFY((RuleCondition{"days_since_played", "equals", 2}).evaluate(show, twoDaysAgo));
  QVERIFY((RuleCondition{"days_since_played", "less_equals", 7}).evaluate(show, twoDaysAgo));
  QVERIFY(!(RuleCondition{"days_since_played", "greater_than", 7}).evaluate(show, twoDaysAgo));

  QVERIFY((RuleCondition{"has_playback_history", "equals", false}).evaluate(show, QDateTime()));
  QVERIFY((RuleCondition{"days_since_played", "greater_than", 7}).evaluate(show, QDateTime()));
  QVERIFY(!(RuleCondition{"days_since_played", "less_equals", 7}).evaluate(show, QDateTime()));

  WatchlistRule rule;
  rule.id = "rule_watching_playback";
  rule.name = "Watching (playback)";
  rule.priority = 1;
  rule.conditions = {{"type", "equals", QStringLiteral("tv")},
                     {"has_playback_history", "equals", true}};
  rule.badgeText = "WATCHING";
  rule.subtitleTemplate = "In progress  •  last played {last_played}";

  QCOMPARE(rule.formatSubtitle(show, twoDaysAgo),
           QStringLiteral("In progress  •  last played ") + twoDaysAgo.toString("dd/MM/yyyy"));
  QCOMPARE(rule.formatSubtitle(show, QDateTime()), QStringLiteral("In progress  •  last played "));

  auto rules = engine.rules();
  rules.prepend(rule);
  engine.setRules(rules);
  const auto restoreRules = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  QCOMPARE(engine.evaluate(show, twoDaysAgo).priority, 1);
  QCOMPARE(engine.evaluate(show, twoDaysAgo).badgeText, QStringLiteral("WATCHING"));

  QCOMPARE(engine.evaluate(show).priority, 3);
}

void RulesTest::testTemplateExpansion() {
  MediaItem show;
  show.id = "tt7000001";
  show.title = "Example Series A";
  show.progress = 1;
  show.totalUnits = 2;
  const QDate nextAir = CommonUi::Dates::today().addDays(20);
  show.nextReleaseDate = nextAir.toString(Qt::ISODate);
  show.lastAirDate = "2022-04-08";
  show.status = "Running";
  show.notes = "Special note";
  show.synopsis = "Exciting plot";

  WatchlistRule rule;
  rule.subtitleTemplate = "MediaItem: {title} ({imdb_id}) | S{watched}->S{latest} | Status: "
                          "{status} | Notes: {notes} | Synopsis: {synopsis}";
  rule.badgeText = "AIR: {next_air} | PREV: {last_air} | S{premiere_season}";

  QCOMPARE(rule.formatSubtitle(show),
           QStringLiteral("MediaItem: Example Series A (tt7000001) | S1->S2 | Status: Running | Notes: "
                          "Special note | Synopsis: Exciting plot"));
  QCOMPARE(rule.formatBadge(show), QStringLiteral("AIR: %1 | PREV: 08/04/2022 | S2")
                                      .arg(nextAir.toString(QStringLiteral("dd/MM/yyyy"))));

  WatchlistRule emptyRule;
  QCOMPARE(emptyRule.formatSubtitle(show), QString());
  QCOMPARE(emptyRule.formatBadge(show), QString());
}

/// One rules file serves every medium, so the season wording has to turn into
/// page wording for books without a second copy of the rules.
void RulesTest::testReadingWordingReplacesVideoWording() {
  MediaItem book;
  book.id = "kindle:example novel-1";
  book.type = "book";
  book.title = "Example Novel C";
  book.unitName = "Page";
  book.progress = 380;
  book.totalUnits = 898;

  MediaItem show = book;
  show.id = "tt1";
  show.type = "tv";
  show.unitName = "Season";
  show.progress = 1;
  show.totalUnits = 5;

  WatchlistRule rule;
  rule.subtitleTemplate = "Watched S{watched}  \u2022  S{latest} Aired";
  rule.badgeText = "WATCHING";

  QCOMPARE(rule.formatSubtitle(book), QStringLiteral("Read 380 pages  \u2022  898 pages total"));
  QCOMPARE(rule.formatBadge(book), QStringLiteral("READING"));
  // Video keeps the shipped wording.
  QCOMPARE(rule.formatSubtitle(show), QStringLiteral("Watched S1  \u2022  S5 Aired"));
  QCOMPARE(rule.formatBadge(show), QStringLiteral("WATCHING"));

  // Manga and light novels read as books do.
  MediaItem manga = book;
  manga.type = "manga";
  QCOMPARE(rule.formatBadge(manga), QStringLiteral("READING"));

  // A wording file replaces the shipped mappings; entries with an empty source
  // are dropped instead of rewriting every badge.
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString wordingPath = dir.path() + QStringLiteral("/wording.json");
  QFile file(wordingPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(R"({"reading": [{"from": "WATCHING", "to": "DEVOURING"},)"
             R"({"from": "", "to": "nowhere"}]})");
  file.close();
  QVERIFY(WatchlistWording::load(wordingPath));
  const auto restoreDefaults = qScopeGuard([]() { WatchlistWording::resetToDefaults(); });
  QCOMPARE(rule.formatBadge(book), QStringLiteral("DEVOURING"));
  // The shipped mappings are gone, so the subtitle is the file's business now.
  QCOMPARE(rule.formatSubtitle(book), QStringLiteral("Watched S380  \u2022  S898 Aired"));
  QCOMPARE(rule.formatBadge(show),
           QStringLiteral("WATCHING")); // video is never rewritten

  // An unreadable file keeps the defaults rather than dropping the mappings.
  QVERIFY(!WatchlistWording::load(dir.path() + QStringLiteral("/absent.json")));
  QCOMPARE(WatchlistWording::readingMappings(),
           WatchlistWording::defaultReadingMappings());

  // The shipped mapping covers every phrase the shipped rules use.
  QVERIFY(WatchlistWording::resetToDefaults());
  QCOMPARE(WatchlistWording::applyToReading(QStringLiteral("WATCHING (Backlog)")),
           QStringLiteral("READING (Backlog)"));
  QCOMPARE(WatchlistWording::applyToReading(QStringLiteral("Ongoing season  \u2022  "
                                                          "Watched S{watched}  \u2022  "
                                                          "Latest S{latest}")),
           QStringLiteral("Ongoing season  \u2022  Read {watched} pages  \u2022  "
                          "{latest} pages total"));
  QCOMPARE(WatchlistWording::applyToReading(QStringLiteral("Not started  \u2022  S{latest} Aired")),
           QStringLiteral("Not started  \u2022  {latest} pages total"));
}

void RulesTest::testRuleValidation() {
  struct ValidationCase {
    const char *name;
    const char *sub;
    const char *badge;
    QList<RuleCondition> conditions;
    bool expectValid;
  };
  const QList<ValidationCase> cases = {
      {"Valid Rule", "Watched {watched}", "Air {next_air}", {{"is_movie", "equals", false}}, true},
      {"   ", "", "", {}, false},
      {"Broken", "Watched {watched", "", {}, false},
      {"Broken", "Watched watched}", "", {}, false},
      {"Broken", "", "Badge {air", {}, false},
      {"Broken Condition", "", "", {{"  ", "equals", true}}, false}};

  for (const auto &tc : cases) {
    WatchlistRule r;
    r.name = QString::fromLatin1(tc.name);
    r.subtitleTemplate = QString::fromLatin1(tc.sub);
    r.badgeText = QString::fromLatin1(tc.badge);
    r.conditions = tc.conditions;
    QCOMPARE(RuleEngine::validateRule(r).isEmpty(), tc.expectValid);
  }
}

void RulesTest::testPersistenceRoundtrip() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath("test_rules.json");

  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  WatchlistRule customRule;
  customRule.id = "custom_top";
  customRule.name = "Custom Top";
  customRule.priority = -1;
  // Advanced rules place themselves inside a shared tier; the rank has to
  // survive the save, or a reload silently changes the list's order.
  customRule.sortRank = 30;
  customRule.badgeText = "VIP";
  customRule.badgeColor = QColor("#e91e63");
  customRule.stripeColor = QColor("#e91e63");
  customRule.subtitleTemplate = "VIP: {title}";
  customRule.conditions = {{"tags", "contains", "VIP"}};

  auto rules = engine.rules();
  rules.prepend(customRule);
  engine.setRules(rules);

  QVERIFY(engine.save(filePath));

  engine.resetToDefaults();
  QCOMPARE(engine.rules().first().id, QStringLiteral("rule_trash"));

  QVERIFY(engine.load(filePath));
  QCOMPARE(engine.rules().first().id, QStringLiteral("custom_top"));
  QCOMPARE(engine.rules().first().badgeColor, QColor("#e91e63"));
  QCOMPARE(engine.rules().first().stripeColor, QColor("#e91e63"));
  QCOMPARE(engine.rules().first().priority, -1);
  QCOMPARE(engine.rules().first().sortRank, 30);
}

void RulesTest::testSaveKeepsANewerFileIntact() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath("rules.json");

  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();
  QVERIFY(engine.save(filePath));

  QJsonObject stored = CommonUi::JsonStore::read(filePath);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 1);
  stored.insert(QStringLiteral("a_field_from_a_newer_build"), 7);
  QVERIFY(CommonUi::JsonStore::write(filePath, stored));
  QVERIFY(engine.save(filePath));
  QCOMPARE(CommonUi::JsonStore::read(filePath)
               .value(QStringLiteral("a_field_from_a_newer_build"))
               .toInt(),
           7);

  stored = CommonUi::JsonStore::read(filePath);
  stored.insert(QStringLiteral("data_revision"), 2);
  QVERIFY(CommonUi::JsonStore::write(filePath, stored));
  const auto fileBytes = [&filePath] {
    QFile file(filePath);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  const QByteArray owned = fileBytes();
  QVERIFY(!engine.save(filePath));
  QCOMPARE(fileBytes(), owned);
}

void RulesTest::testRuleSaveDoesNotDropUnsupportedData() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("rules.json"));

  QJsonObject condition{{QStringLiteral("field"), QStringLiteral("type")},
                        {QStringLiteral("op"), QStringLiteral("equals")},
                        {QStringLiteral("value"), QStringLiteral("tv")},
                        {QStringLiteral("future_condition_data"), 17}};
  QJsonObject editableRule{{QStringLiteral("id"), QStringLiteral("editable")},
                           {QStringLiteral("name"), QStringLiteral("Editable")},
                           {QStringLiteral("priority"), 1},
                           {QStringLiteral("future_rule_data"),
                            QJsonObject{{QStringLiteral("keep"), true}}},
                           {QStringLiteral("conditions"), QJsonArray{condition}}};
  QJsonObject unsupportedRule{{QStringLiteral("id"), QStringLiteral("future")},
                              {QStringLiteral("name"), QStringLiteral("Future")},
                              {QStringLiteral("priority"), 2},
                              {QStringLiteral("conditions"),
                               QJsonArray{QJsonObject{
                                   {QStringLiteral("field"), QStringLiteral("future_field")},
                                   {QStringLiteral("op"), QStringLiteral("equals")},
                                   {QStringLiteral("value"), true}}}}};
  QJsonObject root{{QStringLiteral("rules"),
                    QJsonArray{editableRule, unsupportedRule, QJsonValue(42)}}};
  QFile file(filePath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray original = QJsonDocument(root).toJson();
  QCOMPARE(file.write(original), original.size());
  file.close();

  RuleEngine &engine = RuleEngine::instance();
  QVERIFY(engine.load(filePath));
  QCOMPARE(engine.rules().size(), 1);
  QCOMPARE(engine.rules().first().name, QStringLiteral("Editable"));

  // Saving the unchanged projection is a no-op, so the typed loader does not
  // rewrite away fields or rows it could not represent.
  QVERIFY(engine.save());
  QFile unchangedFile(filePath);
  QVERIFY(unchangedFile.open(QIODevice::ReadOnly));
  QCOMPARE(unchangedFile.readAll(), original);

  QList<WatchlistRule> edited = engine.rules();
  edited[0].name = QStringLiteral("Edited");
  QVERIFY(!engine.saveRules(edited));
  QCOMPARE(engine.rules().first().name, QStringLiteral("Editable"));
  QFile refusedFile(filePath);
  QVERIFY(refusedFile.open(QIODevice::ReadOnly));
  QCOMPARE(refusedFile.readAll(), original);

  const QString supportedPath = tempDir.filePath(QStringLiteral("supported-rules.json"));
  editableRule.remove(QStringLiteral("future_rule_data"));
  QJsonObject supportedCondition{{QStringLiteral("field"), QStringLiteral("type")},
                                 {QStringLiteral("op"), QStringLiteral("equals")},
                                 {QStringLiteral("value"), QStringLiteral("tv")}};
  editableRule.insert(QStringLiteral("conditions"), QJsonArray{supportedCondition});
  QJsonObject supportedRoot{{QStringLiteral("rules"), QJsonArray{editableRule}},
                            {QStringLiteral("future_root_data"),
                             QJsonObject{{QStringLiteral("keep"), true}}}};
  QVERIFY(CommonUi::JsonStore::write(supportedPath, supportedRoot));
  QVERIFY(engine.load(supportedPath));
  edited = engine.rules();
  edited[0].name = QStringLiteral("Saved edit");
  QVERIFY(engine.saveRules(edited));
  const QJsonObject savedRoot = CommonUi::JsonStore::read(supportedPath);
  QCOMPARE(savedRoot.value(QStringLiteral("future_root_data")),
           supportedRoot.value(QStringLiteral("future_root_data")));
  QCOMPARE(savedRoot.value(QStringLiteral("rules")).toArray().first().toObject()
               .value(QStringLiteral("name"))
               .toString(),
           QStringLiteral("Saved edit"));
}

void RulesTest::testWordingSaveKeepsANewerFileIntact() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath("wording.json");

  QVERIFY(WatchlistWording::save(filePath));
  QJsonObject stored = CommonUi::JsonStore::read(filePath);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 1);
  stored.insert(QStringLiteral("a_field_from_a_newer_build"), 5);
  QVERIFY(CommonUi::JsonStore::write(filePath, stored));
  QVERIFY(WatchlistWording::save(filePath));
  QCOMPARE(CommonUi::JsonStore::read(filePath)
               .value(QStringLiteral("a_field_from_a_newer_build"))
               .toInt(),
           5);

  stored = CommonUi::JsonStore::read(filePath);
  stored.insert(QStringLiteral("data_revision"), 2);
  QVERIFY(CommonUi::JsonStore::write(filePath, stored));
  const auto fileBytes = [&filePath] {
    QFile file(filePath);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  const QByteArray owned = fileBytes();
  QVERIFY(!WatchlistWording::save(filePath));
  QCOMPARE(fileBytes(), owned);
}

void RulesTest::testWordingSaveDoesNotDropUnsupportedData() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("wording.json"));
  QJsonObject mapping{{QStringLiteral("from"), QStringLiteral("WATCHING")},
                      {QStringLiteral("to"), QStringLiteral("READING")},
                      {QStringLiteral("future_mapping_data"), 23}};
  QJsonObject root{{QStringLiteral("reading"), QJsonArray{mapping, QJsonValue(42)}},
                   {QStringLiteral("future_root_data"),
                    QJsonObject{{QStringLiteral("keep"), true}}}};
  QFile file(filePath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray original = QJsonDocument(root).toJson();
  QCOMPARE(file.write(original), original.size());
  file.close();

  QVERIFY(WatchlistWording::load(filePath));
  QVERIFY(WatchlistWording::save());
  QFile unchangedFile(filePath);
  QVERIFY(unchangedFile.open(QIODevice::ReadOnly));
  QCOMPARE(unchangedFile.readAll(), original);

  // Reset is an explicit replacement of the owned mapping list. It retains
  // unrelated root data while replacing unsupported rows with current defaults.
  QVERIFY(WatchlistWording::resetToDefaults());
  const QJsonObject reset = CommonUi::JsonStore::read(filePath);
  QCOMPARE(reset.value(QStringLiteral("future_root_data")),
           root.value(QStringLiteral("future_root_data")));
  const QJsonArray resetMappings = reset.value(QStringLiteral("reading")).toArray();
  QCOMPARE(resetMappings.size(), WatchlistWording::defaultReadingMappings().size());
  for (const auto &value : resetMappings) {
    QVERIFY(value.isObject());
    QVERIFY(!value.toObject().contains(QStringLiteral("future_mapping_data")));
  }
}

// A hand-edited watchlist_rules.json is the only way a rule reaches the
// evaluator unchecked. A condition the engine cannot evaluate is always false,
// so such a rule would silently never fire; an unconditional rule is always
// true, so it would silently disable every rule below it. Loading must drop
// both instead of leaving them to mis-evaluate.
void RulesTest::testLoadDropsRulesItCannotEvaluate() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString filePath = tempDir.filePath(QStringLiteral("watchlist_rules.json"));

  auto rule = [](const QString &id, const QString &name, const QJsonArray &conditions) {
    QJsonObject object;
    object["id"] = id;
    object["name"] = name;
    object["badge_text"] = name;
    object["priority"] = 0;
    if (!conditions.isEmpty()) {
      object["conditions"] = conditions;
    }
    return object;
  };
  auto condition = [](const QString &field, const QString &op, const QJsonValue &value) {
    QJsonObject object;
    object["field"] = field;
    object["op"] = op;
    object["value"] = value;
    return object;
  };

  QJsonArray rules;
  rules.append(rule(QStringLiteral("kept_tv"), QStringLiteral("Kept TV"),
                     {condition(QStringLiteral("type"), QStringLiteral("equals"),
                                QStringLiteral("tv"))}));
  // A typo in a field name must not become a rule that can never match.
  rules.append(rule(QStringLiteral("typo_field"), QStringLiteral("Typo Field"),
                     {condition(QStringLiteral("seasons_behind_"), QStringLiteral("equals"), 1)}));
  // Nor may an unknown operator.
  rules.append(rule(QStringLiteral("typo_op"), QStringLiteral("Typo Operator"),
                     {condition(QStringLiteral("progress"), QStringLiteral("more_than"), 1)}));
  // Nor a placeholder the schema does not know.
  rules.append(rule(QStringLiteral("typo_token"), QStringLiteral("Typo Token"),
                     {condition(QStringLiteral("type"), QStringLiteral("equals"),
                                QStringLiteral("tv"))}));
  // An unconditional rule anywhere but last would shadow the rest of the file.
  rules.append(rule(QStringLiteral("shadow"), QStringLiteral("Shadow"), {}));
  rules.append(rule(QStringLiteral("fallback"), QStringLiteral("Fallback"), {}));
  // Only the last rule is an intentional catch-all.
  QJsonObject typoToken = rules.at(3).toObject();
  typoToken["subtitle_template"] = QStringLiteral("S{latest_seasons}");
  rules.replace(3, typoToken);

  QJsonObject root;
  root["rules"] = rules;
  QFile file(filePath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QJsonDocument(root).toJson());
  file.close();

  RuleEngine &engine = RuleEngine::instance();
  QVERIFY(engine.load(filePath));
  const auto restoreDefaults =
      qScopeGuard([&engine]() { engine.resetToDefaults(); });

  // The three broken rules and the misplaced catch-all are reported and dropped.
  QCOMPARE(engine.loadProblems().size(), 4);
  QCOMPARE(engine.rules().size(), 2);
  QCOMPARE(engine.rules().first().id, QStringLiteral("kept_tv"));
  QCOMPARE(engine.rules().last().id, QStringLiteral("fallback"));

  MediaItem show;
  show.id = QStringLiteral("tt_rules_load");
  show.type = QStringLiteral("tv");
  // The broken rules sit between the two kept ones: a TV show must reach the
  // first kept rule, and a movie must fall through to the kept catch-all.
  QCOMPARE(engine.evaluate(show).badgeText, QStringLiteral("Kept TV"));
  show.type = QStringLiteral("movie");
  QCOMPARE(engine.evaluate(show).badgeText, QStringLiteral("Fallback"));

  // A fully usable file reports nothing, so the shipped rules stay clean.
  QVERIFY(engine.load(QFINDTESTDATA(QStringLiteral("fixtures/watchlist_rules.json"))));
  QVERIFY2(engine.loadProblems().isEmpty(),
           qPrintable(engine.loadProblems().join(QStringLiteral("; "))));
}

/// load() only honours an unconditional rule as the final fallback, so the builder
/// has to refuse writing one anywhere else: an older build accepted it, saved it,
/// and the rule was silently gone on the next launch.
void RulesTest::testUnconditionalRuleMustBeLast() {
  RuleEngine &engine = RuleEngine::instance();
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  WatchlistRule catchAll;
  catchAll.id = "catch_all";
  catchAll.name = "Catch All";
  catchAll.priority = 5;
  catchAll.badgeText = QStringLiteral("ALL");
  QVERIFY2(RuleEngine::validateRule(catchAll, true).isEmpty(),
           "the final rule may be an unconditional fallback");
  QVERIFY2(!RuleEngine::validateRule(catchAll, false).isEmpty(),
           "a mid-list unconditional rule shadows every rule below it");

  WatchlistRule conditional;
  conditional.id = "conditional";
  conditional.name = "Conditional";
  conditional.priority = 1;
  conditional.badgeText = QStringLiteral("COND");
  conditional.conditions = {{"is_watched", "equals", true}};

  engine.setRules({catchAll, conditional});
  RuleBuilderWidget refused;
  QVERIFY2(!refused.saveChanges(), "the builder must not write a rule load() would drop");
  QVERIFY(!refused.validationError().isEmpty());

  // In the only position load() accepts, the same rule round-trips through the file.
  // Point the engine at this test's own file first: the builder saves through it.
  const QString rulesPath = m_rulesDir.filePath(QStringLiteral("builder-rules.json"));
  engine.load(rulesPath); // missing file: only sets the save/load target
  engine.setRules({conditional, catchAll});
  RuleBuilderWidget accepted;
  QVERIFY2(accepted.saveChanges(), qPrintable(accepted.validationError()));
  QVERIFY2(engine.load(rulesPath), "the file the builder wrote must load back");
  QCOMPARE(engine.rules().size(), 2);
  QVERIFY2(engine.loadProblems().isEmpty(), qPrintable(engine.loadProblems().join("; ")));
}

void RulesTest::testSavesStayInsideTheTestSandbox() {
  // The builder saves through the engine's default path. That path must be the
  // test sandbox: writing the suite must never touch the user's real
  // watchlist_rules.json (a previous run replaced it with a test rule).
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();
  const int defaultCount = engine.rules().size();
  const QString sandboxFile = m_rulesDir.filePath(QStringLiteral("watchlist_rules.json"));
  QFile::remove(sandboxFile);
  QVERIFY(!engine.load(sandboxFile)); // establish that this is an intentional fresh file
  QVERIFY(engine.save());
  QVERIFY(QFile::exists(sandboxFile));
  QVERIFY(engine.load(sandboxFile));
  QCOMPARE(engine.rules().size(), defaultCount);
}

void RulesTest::testCustomOrderingTakesPrecedence() {
  RuleEngine &engine = RuleEngine::instance();

  WatchlistRule customRule;
  customRule.id = "anime_top";
  customRule.name = "Anime Top Priority";
  customRule.priority = -5;
  customRule.conditions = {{"tags", "contains", "ANIME"}};
  customRule.badgeText = "ANIME";
  customRule.subtitleTemplate = "Anime Series";

  auto currentRules = engine.rules();
  currentRules.prepend(customRule);
  engine.setRules(currentRules);

  MediaItem regularShow;
  regularShow.id = "tt1";
  regularShow.title = "Regular MediaItem";
  regularShow.progress = 1;
  regularShow.totalUnits = 2;
  regularShow.type = QStringLiteral("tv");
  // A second season that aired after the watched mark is a NEW SEASON, which
  // is the default priority 0 this ordering test compares against.
  regularShow.progressUpdatedAt = QDateTime::currentDateTimeUtc().addDays(-10);
  regularShow.lastAirDate =
      QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);

  MediaItem animeShow;
  animeShow.id = "tt2";
  animeShow.title = "Anime MediaItem";
  animeShow.tags = {"ANIME"};
  animeShow.progress = 0;
  animeShow.totalUnits = 1;

  auto resRegular = engine.evaluate(regularShow);
  auto resAnime = engine.evaluate(animeShow);

  QCOMPARE(resRegular.priority, 0);
  QCOMPARE(resAnime.priority, -5);
}

void RulesTest::testModelReactsToRuleChanges() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  MediaItem regularShow;
  regularShow.id = "tt_normal";
  regularShow.title = "Normal Priority 0";
  regularShow.type = QStringLiteral("tv");
  regularShow.progress = 1;
  regularShow.totalUnits = 2;
  regularShow.progressUpdatedAt = QDateTime::currentDateTimeUtc().addDays(-10);
  regularShow.lastAirDate =
      QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);

  MediaItem boostedShow;
  boostedShow.id = "tt_boost";
  boostedShow.title = "Boosted by Tag";
  boostedShow.tags = {"PRIORITY_BOOST"};
  boostedShow.type = QStringLiteral("tv");
  boostedShow.progress = 0;
  boostedShow.totalUnits = 1;

  WatchlistModel model;
  // Rule ordering is asserted over the plain view, not the recent one.
  model.setSortByRecentlyWatched(false);
  model.setShows({regularShow, boostedShow});


  QCOMPARE(idAt(model, 0), QStringLiteral("tt_normal"));
  QCOMPARE(idAt(model, 1), QStringLiteral("tt_boost"));

  WatchlistRule boostRule;
  boostRule.id = "boost_rule";
  boostRule.name = "Boosted";
  boostRule.priority = -10;
  boostRule.conditions = {{"tags", "contains", "PRIORITY_BOOST"}};

  auto rules = engine.rules();
  rules.prepend(boostRule);

  QSignalSpy modelResetSpy(&model, &QAbstractItemModel::modelReset);
  engine.setRules(rules);

  QCOMPARE(modelResetSpy.count(), 1);
  QCOMPARE(idAt(model, 0), QStringLiteral("tt_boost"));
  QCOMPARE(idAt(model, 1), QStringLiteral("tt_normal"));
}

void RulesTest::testRuleBuilderUndoRedo() {
  RuleBuilderWidget widget;
  QVERIFY(!widget.canUndo());
  QVERIFY(!widget.canRedo());

  widget.onAddRule();
  QVERIFY(widget.canUndo());
  QVERIFY(!widget.canRedo());

  widget.undo();
  QVERIFY(!widget.canUndo());
  QVERIFY(widget.canRedo());

  widget.redo();
  QVERIFY(widget.canUndo());
  QVERIFY(!widget.canRedo());

  widget.moveRuleRow(1, 0);
  QVERIFY(widget.canUndo());
  widget.undo();
  QVERIFY(widget.canRedo());
  widget.redo();

  widget.onDeleteRule();
  QVERIFY(widget.canUndo());
  widget.undo();
  QVERIFY(widget.canUndo());
}

void RulesTest::testRuleBuilderConditionEditsAreUndoable() {
  RuleEngine &engine = RuleEngine::instance();
  WatchlistRule rule;
  rule.id = "undo_conditions";
  rule.name = "Undo conditions";
  rule.priority = 4;
  rule.conditions = {{"type", "equals", QStringLiteral("tv")}};
  engine.setRules({rule});
  const auto restoreEngine = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  RuleBuilderWidget widget;
  auto *table = widget.findChild<QTableWidget *>();
  QVERIFY(table);
  QVERIFY(!widget.canUndo());

  // A dropdown commit is an undo step, like adding or deleting a rule.
  table->item(0, 0)->setText(QStringLiteral("is_watched"));
  QApplication::processEvents();
  QVERIFY(widget.canUndo());

  widget.undo();
  QApplication::processEvents();
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("type"));
  QVERIFY(!widget.canUndo());

  widget.redo();
  QApplication::processEvents();
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("is_watched"));

  // The value editor commits too, so Ctrl+Z reaches it as well.
  auto *check = qobject_cast<QCheckBox *>(table->cellWidget(0, 2));
  QVERIFY(check);
  QVERIFY(!check->isChecked());
  check->setChecked(true);
  QVERIFY(widget.canUndo());
  widget.undo();
  QApplication::processEvents();
  auto *restored = qobject_cast<QCheckBox *>(table->cellWidget(0, 2));
  QVERIFY(restored);
  QVERIFY(!restored->isChecked());
}

void RulesTest::testRuleBuilderUndoBranchClearedByNewEdits() {
  RuleBuilderWidget widget;

  widget.onAddRule();
  QVERIFY(widget.canUndo());

  widget.undo();
  QVERIFY(widget.canRedo());
  QVERIFY(!widget.canUndo());

  widget.onAddRule();
  QVERIFY(!widget.canRedo());
  QVERIFY(widget.canUndo());

  widget.undo();
  widget.undo();
  QVERIFY(!widget.canUndo());
}

void RulesTest::testRuleBuilderNoOpDoesNotCreateHistory() {
  RuleBuilderWidget widget;

  widget.moveRuleRow(0, -1);
  QVERIFY(!widget.canUndo());

  widget.onAddRule();
  QVERIFY(widget.canUndo());
  widget.undo();
  QVERIFY(!widget.canUndo());

  widget.moveRuleRow(-1, 0);
  QVERIFY(!widget.canUndo());
}

void RulesTest::testMultiMediaRuleEvaluation() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  MediaItem book;
  book.id = "ol:OL893415W";
  book.type = "book";
  book.title = "Example Book";
  book.creator = "Carlos Sisi";
  book.unitName = "Page";
  const auto bookRes = engine.evaluate(book);
  QCOMPARE(bookRes.priority, 3);
  QCOMPARE(bookRes.subtitle, QStringLiteral("Carlos Sisi  •  Not started"));

  MediaItem reading = book;
  reading.status = "Reading";
  reading.progress = 120;
  reading.totalUnits = 400;
  const auto readingRes = engine.evaluate(reading);
  QCOMPARE(readingRes.priority, 0);
  QCOMPARE(readingRes.badgeText, QStringLiteral("READING"));
  QCOMPARE(readingRes.subtitle, QStringLiteral("Page 120 of 400"));

  MediaItem game;
  game.id = "igdb:990001";
  game.type = "game";
  game.title = "Elden Ring";
  game.creator = "FromSoftware";
  const auto pendingGame = engine.evaluate(game);
  QCOMPARE(pendingGame.priority, 3);
  QCOMPARE(pendingGame.badgeText, QStringLiteral("GAME"));

  game.status = "Playing";
  const auto playingGame = engine.evaluate(game);
  QCOMPARE(playingGame.priority, 0);
  QCOMPARE(playingGame.badgeText, QStringLiteral("PLAYING"));

  MediaItem upcomingGame = game;
  upcomingGame.status.clear();
  const QDate gameRelease = CommonUi::Dates::today().addDays(14);
  upcomingGame.nextReleaseDate = gameRelease.toString(Qt::ISODate);
  const auto upcomingRes = engine.evaluate(upcomingGame);
  QCOMPARE(upcomingRes.priority, 1);
  QCOMPARE(upcomingRes.badgeText,
           QStringLiteral("Release: %1").arg(gameRelease.toString(QStringLiteral("dd/MM/yyyy"))));
}

void RulesTest::testInProgressRulesDeriveFromTheMedium() {
  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();

  struct MediumCase {
    const char *type;
    const char *status;
    std::optional<quint32> progress;
    std::optional<quint32> total;
    bool completed;
    bool expectInProgress;
    int expectPriority;
    const char *expectBadge;
  };
  const QList<MediumCase> cases = {
      // books keep the provider status ("Running"/"Ended"); the counter marks them as read
      {"book", "Running", 120, 400, false, true, 0, "READING"},
      {"manga", "", 5, 380, false, true, 0, "READING"},
      {"novel", "", 1, 12, false, true, 0, "READING"},
      // unstarted reading media keeps its fallback tier
      {"book", "", 0, 400, false, false, 3, ""},
      // progress == total completes the item without any completedAt
      {"book", "Running", 400, 400, false, false, 4, "COMPLETED"},
      // an explicit completedAt wins over the counter
      {"manga", "", 100, 400, true, false, 4, "COMPLETED"},
      // games follow the user-picked status
      {"game", "Playing", std::nullopt, std::nullopt, false, true, 0, "PLAYING"},
      {"game", "On hold", std::nullopt, std::nullopt, false, false, 3, "GAME"},
      // video keeps its season-based tiers and never enters a reading tier
      {"tv", "Running", 1, 3, false, false, 3, ""},
      {"movie", "", std::nullopt, std::nullopt, false, false, 3, "MOVIE"},
  };

  for (const MediumCase &c : cases) {
    MediaItem item;
    item.id = QStringLiteral("id:%1").arg(QLatin1String(c.type));
    item.type = QLatin1String(c.type);
    item.title = QStringLiteral("Title");
    item.status = QLatin1String(c.status);
    item.progress = c.progress;
    item.totalUnits = c.total;
    if (c.completed) {
      item.completedAt = QDateTime::currentDateTimeUtc();
    }

    const QByteArray label = QByteArray(c.type) + "/" + QByteArray(c.status);
    QVERIFY2(item.isInProgress() == c.expectInProgress, label.constData());
    QVERIFY2(item.priority() == c.expectPriority, label.constData());

    const auto result = engine.evaluate(item);
    QVERIFY2(result.priority == c.expectPriority, label.constData());
    QCOMPARE(result.badgeText, QLatin1String(c.expectBadge));
  }
}

void RulesTest::testDaemonDerivedEvaluationIsUsedWhenPresent() {
  QJsonObject derived;
  derived.insert(QStringLiteral("rule_id"), QStringLiteral("rule_ignored"));
  derived.insert(QStringLiteral("priority"), 42);
  derived.insert(QStringLiteral("sort_rank"), 3);
  derived.insert(QStringLiteral("badge_text"), QStringLiteral("DAEMON"));
  derived.insert(QStringLiteral("subtitle"), QStringLiteral("From daemon"));
  QJsonObject root;
  root.insert(QStringLiteral("id"), QStringLiteral("tt-derived"));
  root.insert(QStringLiteral("type"), QStringLiteral("tv"));
  root.insert(QStringLiteral("title"), QStringLiteral("Derived"));
  root.insert(QStringLiteral("derived"), derived);

  const MediaItem parsed = MediaItem::fromJsonObject(root);
  QVERIFY(parsed.hasDerivedEvaluation);
  QCOMPARE(parsed.derivedRuleId, QStringLiteral("rule_ignored"));
  const auto result = RuleEngine::instance().evaluateDerived(parsed);
  QVERIFY(result.has_value());
  QCOMPARE(result->priority, 42);
  QCOMPARE(result->sortRank, 3);
  QCOMPARE(result->badgeText, QStringLiteral("DAEMON"));
  QCOMPARE(result->subtitle, QStringLiteral("From daemon"));
  QVERIFY(!parsed.toJsonObject().contains(QStringLiteral("derived")));

  MediaItem unknownRule = parsed;
  unknownRule.derivedRuleId = QStringLiteral("rule_removed");
  QVERIFY(!RuleEngine::instance().evaluateDerived(unknownRule).has_value());
}

void RulesTest::testStripeAndBadgeShareRuleColor() {
  RuleEngine &engine = RuleEngine::instance();
  const auto restoreDefaults = qScopeGuard([&engine]() { engine.resetToDefaults(); });

  WatchlistRule rule;
  rule.id = QStringLiteral("shared_color_rule");
  rule.name = QStringLiteral("Shared Color");
  rule.priority = 1;
  rule.badgeText = QStringLiteral("WATCHING");
  rule.badgeColor = QColor(QStringLiteral("#00bcd4"));
  rule.stripeColor = QColor(QStringLiteral("#ff0000"));
  rule.conditions = {{QStringLiteral("type"), QStringLiteral("equals"), QStringLiteral("tv")}};

  WatchlistRule stripeOnly;
  stripeOnly.id = QStringLiteral("stripe_only_rule");
  stripeOnly.name = QStringLiteral("Stripe Only");
  stripeOnly.priority = 2;
  stripeOnly.stripeColor = QColor(QStringLiteral("#7b1e1e"));

  engine.setRules({rule, stripeOnly});

  MediaItem tv = makeShow(QStringLiteral("tt_shared_tv"), QStringLiteral("TV"), 0, 1);
  const auto tvEval = engine.evaluate(tv);
  QCOMPARE(tvEval.badgeColor, QColor(QStringLiteral("#00bcd4")));
  QCOMPARE(tvEval.stripeColor, QColor(QStringLiteral("#00bcd4")));

  tv.hasDerivedEvaluation = true;
  tv.derivedRuleId = rule.id;
  tv.derivedBadgeText = QStringLiteral("WATCHING");
  const auto derivedEval = engine.evaluateDerived(tv);
  QVERIFY(derivedEval.has_value());
  QCOMPARE(derivedEval->badgeColor, QColor(QStringLiteral("#00bcd4")));
  QCOMPARE(derivedEval->stripeColor, QColor(QStringLiteral("#00bcd4")));

  MediaItem movie = makeMovie(QStringLiteral("tt_shared_movie"), QStringLiteral("Movie"));
  const auto movieEval = engine.evaluate(movie);
  QCOMPARE(movieEval.badgeColor, QColor(QStringLiteral("#7b1e1e")));
  QCOMPARE(movieEval.stripeColor, QColor(QStringLiteral("#7b1e1e")));
}

void RulesTest::testRuleBuilderTemplateCompletersAttached() {
  RuleBuilderWidget widget;
  widget.show();
  QApplication::processEvents();
  QVERIFY(widget.subtitleCompleter());
  QVERIFY(widget.badgeCompleter());
  QVERIFY(widget.subtitleTemplateEdit());
  QCOMPARE(widget.subtitleCompleter()->editor(), widget.subtitleTemplateEdit());
  QCOMPARE(widget.badgeCompleter()->editor(), widget.badgeTextEdit());

  const QStringList names = widget.subtitleCompleter()->variableNames();
  QVERIFY(names.contains(QStringLiteral("watched")));
  QVERIFY(names.contains(QStringLiteral("latest")));
  QVERIFY(names.contains(QStringLiteral("title")));

  QLineEdit *edit = widget.subtitleTemplateEdit();
  edit->setFocus();
  QVERIFY(edit->hasFocus());
  edit->setText(QStringLiteral("Watched S"));
  edit->setCursorPosition(9);

  QTest::keyClick(edit, Qt::Key_Space, Qt::ControlModifier);
  QApplication::processEvents();
  QVERIFY(widget.subtitleCompleter()->popup());
  QVERIFY(widget.subtitleCompleter()->popup()->isVisible());
  auto *popup = widget.subtitleCompleter()->popup();
  const int rowHeight = popup->sizeHintForRow(0);
  QVERIFY(rowHeight > 0);
  const int threeRowsHeight = rowHeight * 3 + popup->frameWidth() * 2 + 8;
  QVERIFY(popup->height() <= threeRowsHeight);

  QTest::keyClick(edit, Qt::Key_Return);
  QVERIFY(edit->text().contains('{'));

  edit->clear();
  QTest::keyClicks(edit, QStringLiteral("{"));
  QApplication::processEvents();
  QVERIFY(popup->isVisible());
  QVERIFY(popup->height() > threeRowsHeight);
}

QTEST_MAIN(RulesTest)
#include "rules_test.moc"
