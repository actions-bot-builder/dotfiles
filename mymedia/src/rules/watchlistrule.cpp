#include "rules/watchlistrule.h"
#include "core/config.h"
#include <common-qt/date_utils.h>
#include "app/styles.h"
#include "rules/watchlistwording.h"
#include "api/watchlistpersistence.h"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>
#include <QFileInfo>
#include <QSet>

namespace {

// Bump when the stored keys change: older builds then leave the rules alone.
constexpr int kRulesRevision = 1;

bool hasOnlyKeys(const QJsonObject &object, const QSet<QString> &allowed) {
  for (const QString &key : object.keys()) {
    if (!allowed.contains(key)) {
      return false;
    }
  }
  return true;
}

bool readEditableRules(const QJsonObject &root, QList<WatchlistRule> *rules) {
  static const QSet<QString> ruleFields{
      QStringLiteral("id"), QStringLiteral("name"), QStringLiteral("priority"),
      QStringLiteral("sort_rank"), QStringLiteral("badge_text"),
      QStringLiteral("badge_color"), QStringLiteral("stripe_color"),
      QStringLiteral("subtitle_template"), QStringLiteral("conditions")};
  static const QSet<QString> conditionFields{
      QStringLiteral("field"), QStringLiteral("op"), QStringLiteral("value")};

  const QJsonValue rulesValue = root.value(QStringLiteral("rules"));
  if (!rulesValue.isArray() || rulesValue.toArray().isEmpty()) {
    return false;
  }

  QList<WatchlistRule> parsed;
  const QJsonArray array = rulesValue.toArray();
  parsed.reserve(array.size());
  for (const auto &value : array) {
    if (!value.isObject()) {
      return false;
    }
    const QJsonObject object = value.toObject();
    if (!hasOnlyKeys(object, ruleFields)) {
      return false;
    }
    if (object.contains(QStringLiteral("conditions"))) {
      const QJsonValue conditionsValue = object.value(QStringLiteral("conditions"));
      if (!conditionsValue.isArray()) {
        return false;
      }
      for (const auto &conditionValue : conditionsValue.toArray()) {
        if (!conditionValue.isObject() ||
            !hasOnlyKeys(conditionValue.toObject(), conditionFields)) {
          return false;
        }
      }
    }
    parsed.append(WatchlistRule::fromJsonObject(object));
  }

  for (int index = 0; index < parsed.size(); ++index) {
    if (!RuleEngine::validateRule(parsed.at(index), index == parsed.size() - 1).isEmpty()) {
      return false;
    }
  }
  *rules = std::move(parsed);
  return true;
}

} // namespace

namespace {

using RuleOperator = RuleSchema::Operator;

bool compareText(const QString &lhs, RuleOperator op, const QString &rhs) {
  const QString left = lhs.trimmed();
  const QString right = rhs.trimmed();
  switch (op) {
  case RuleOperator::Equals:
    return left.compare(right, Qt::CaseInsensitive) == 0;
  case RuleOperator::NotEquals:
    return left.compare(right, Qt::CaseInsensitive) != 0;
  case RuleOperator::Contains:
    return left.contains(right, Qt::CaseInsensitive);
  case RuleOperator::NotContains:
    return !left.contains(right, Qt::CaseInsensitive);
  default:
    return false;
  }
}

bool compareBool(bool lhs, RuleOperator op, bool rhs) {
  switch (op) {
  case RuleOperator::Equals:
    return lhs == rhs;
  case RuleOperator::NotEquals:
    return lhs != rhs;
  default:
    return false;
  }
}

bool compareInt(int lhs, RuleOperator op, int rhs) {
  switch (op) {
  case RuleOperator::Equals:
    return lhs == rhs;
  case RuleOperator::NotEquals:
    return lhs != rhs;
  case RuleOperator::GreaterThan:
    return lhs > rhs;
  case RuleOperator::GreaterEquals:
    return lhs >= rhs;
  case RuleOperator::LessThan:
    return lhs < rhs;
  case RuleOperator::LessEquals:
    return lhs <= rhs;
  default:
    return false;
  }
}

bool compareTags(const QStringList &tags, RuleOperator op, const QString &rhs) {
  const bool has = tags.contains(rhs.trimmed(), Qt::CaseInsensitive);
  switch (op) {
  case RuleOperator::Equals:
  case RuleOperator::Contains:
    return has;
  case RuleOperator::NotEquals:
  case RuleOperator::NotContains:
    return !has;
  default:
    return false;
  }
}


}
bool RuleCondition::evaluate(const MediaItem &show, const QDateTime &lastPlayed,
                             const QDateTime &now) const {
  const RuleSchema::FieldSpec *spec = RuleSchema::field(field);
  const RuleSchema::OperatorSpec *operatorSpec = RuleSchema::op(op);
  if (!spec || !operatorSpec) {
    return false;
  }

  const QVariant lhs = spec->read(show, lastPlayed, now);
  switch (spec->type) {
  case RuleSchema::FieldType::Boolean:
    return compareBool(lhs.toBool(), operatorSpec->op, value.toBool());
  case RuleSchema::FieldType::Integer:
    return compareInt(lhs.toInt(), operatorSpec->op, value.toInt());
  case RuleSchema::FieldType::Text:
    return compareText(lhs.toString(), operatorSpec->op, value.toString());
  case RuleSchema::FieldType::Tags:
    return compareTags(lhs.toStringList(), operatorSpec->op, value.toString());
  }
  return false;
}

QJsonObject RuleCondition::toJsonObject() const {
  return CommonUi::JsonMapping::toObject(*this, jsonFields());
}

RuleCondition RuleCondition::fromJsonObject(const QJsonObject &obj) {
  return CommonUi::JsonMapping::fromObject<RuleCondition>(obj, jsonFields());
}

bool WatchlistRule::matches(const MediaItem &show, const QDateTime &lastPlayed,
                            const QDateTime &now) const {
  for (const auto &cond : conditions) {
    if (!cond.evaluate(show, lastPlayed, now)) {
      return false;
    }
  }
  return true;
}

static QString expandShowPlaceholders(const QString &tmpl, const MediaItem &show,
                                      const QDateTime &lastPlayed = {}) {
  if (tmpl.isEmpty()) {
    return QString();
  }
  QString res = tmpl;
  // The placeholder list is the schema's, so a token can never be accepted in
  // validation or advertised by the builder without also being expanded here.
  for (const auto &spec : RuleSchema::placeholders()) {
    res.replace(spec.token, spec.read(show, lastPlayed));
  }
  return res;
}

QString WatchlistRule::formatSubtitle(const MediaItem &show, const QDateTime &lastPlayed,
                                      const QDateTime &) const {
  // The wording file rewrites the template, not the expanded text, so its
  // entries can be written with the same placeholders the builder offers.
  return expandShowPlaceholders(WatchlistWording::apply(show, subtitleTemplate), show, lastPlayed);
}

QString WatchlistRule::formatBadge(const MediaItem &show, const QDateTime &lastPlayed,
                                   const QDateTime &) const {
  return expandShowPlaceholders(WatchlistWording::apply(show, badgeText), show, lastPlayed);
}

QJsonObject WatchlistRule::toJsonObject() const {
  QJsonObject obj = CommonUi::JsonMapping::toObject(*this, jsonFields());
  QJsonArray condArr;
  for (const auto &c : conditions) {
    condArr.append(c.toJsonObject());
  }
  if (!condArr.isEmpty())
    obj["conditions"] = condArr;
  return obj;
}

WatchlistRule WatchlistRule::fromJsonObject(const QJsonObject &obj) {
  WatchlistRule r = CommonUi::JsonMapping::fromObject<WatchlistRule>(obj, jsonFields());
  const QJsonArray arr = obj.value("conditions").toArray();
  for (const auto &v : arr) {
    if (v.isObject()) {
      r.conditions.append(RuleCondition::fromJsonObject(v.toObject()));
    }
  }
  return r;
}

RuleEngine &RuleEngine::instance() {
  static RuleEngine s_instance;
  return s_instance;
}

RuleEngine::RuleEngine(QObject *parent) : QObject(parent) {
  resetToDefaults();
  load();
}

QString RuleEngine::defaultRulesFilePath() {
  return Config::defaultDataDir() + "/watchlist_rules.json";
}

QList<WatchlistRule> RuleEngine::defaultRules() const {
  QList<WatchlistRule> list;
  const auto add = [&list](QString id, QString name, QList<RuleCondition> conditions, int priority,
                           QString badgeText, QColor badgeColor, QColor stripeColor,
                           QString subtitleTemplate) {
    list.append(WatchlistRule{.id = std::move(id),
                              .name = std::move(name),
                              .conditions = std::move(conditions),
                              .priority = priority,
                              .badgeText = std::move(badgeText),
                              .badgeColor = std::move(badgeColor),
                              .stripeColor = std::move(stripeColor),
                              .subtitleTemplate = std::move(subtitleTemplate)});
  };

  add("rule_trash", "Soft-deleted / Trash", {{"is_deleted", "equals", true}}, 100, "TRASH",
      themeColor(ColorRole::DimText), themeColor(ColorRole::DimText), "Soft-deleted");
  add("rule_ignored", "Ignored", {{"is_ignored", "equals", true}}, 90, "IGNORED",
      themeColor(ColorRole::DimText), themeColor(ColorRole::DimText), "");
  add("rule_playing_game", "Actively Playing Game",
      {{"type", "equals", "game"},
       {"is_in_progress", "equals", true},
       {"is_backlog", "equals", false}},
      0, "PLAYING", CommonUi::themeColor(CommonUi::ColorRole::Violet),
      CommonUi::themeColor(CommonUi::ColorRole::Violet), "Currently playing");
  add("rule_reading", "Actively Reading",
      {{"is_in_progress", "equals", true},
       {"is_reading", "equals", true},
       {"is_backlog", "equals", false}},
      0, "READING", CommonUi::themeColor(CommonUi::ColorRole::Teal),
      CommonUi::themeColor(CommonUi::ColorRole::Teal), "{unit_name} {progress} of {total_units}");
  add("rule_tracked_season", "Tracked Season Aired",
      {{"has_tracked_season_aired", "equals", true}, {"is_backlog", "equals", false}}, 0,
      "NEW SEASON", themeColor(ColorRole::SuccessText), themeColor(ColorRole::SuccessText),
      "Season {premiere_season} aired  \u2022  Tracked");
  add("rule_new_season", "New Season Ready",
      {{"type", "equals", "tv"},
       {"is_backlog", "equals", false},
       {"watched_seasons", "greater_than", 0},
       {"seasons_behind", "equals", 1},
       {"season_aired_after_mark", "equals", true}},
      0, "NEW SEASON", themeColor(ColorRole::SuccessText), themeColor(ColorRole::SuccessText),
      "Watched S{watched}  \u2022  S{latest} Aired");
  add("rule_new_season_after_break", "New Season After a Long Break",
      {{"type", "equals", "tv"},
       {"is_backlog", "equals", false},
       {"watched_seasons", "greater_than", 0},
       {"seasons_behind", "greater_equals", 1},
       {"season_aired_after_mark", "equals", true},
       {"days_since_mark", "greater_than", 180}},
      0, "NEW SEASON", themeColor(ColorRole::SuccessText), themeColor(ColorRole::SuccessText),
      "Watched S{watched}  \u2022  S{latest} Aired");
  add("rule_upcoming_release", "Upcoming Release",
      {{"has_upcoming_release", "equals", true}, {"is_backlog", "equals", false}}, 1,
      "Release: {next_release}", CommonUi::themeColor(CommonUi::ColorRole::Orange),
      CommonUi::themeColor(CommonUi::ColorRole::Orange), "Awaiting release");
  add("rule_backlog", "Backlog Queue",
      {{"is_backlog", "equals", true}, {"is_completed", "equals", false}}, 2, "BACKLOG",
      themeColor(ColorRole::Accent), themeColor(ColorRole::Accent), "");
  add("rule_pending_movie", "Pending Movies",
      {{"type", "equals", "movie"}, {"is_completed", "equals", false}}, 3, "MOVIE",
      themeColor(ColorRole::Accent), themeColor(ColorRole::Accent), "Pending Movie");
  add("rule_unwatched_series", "Unwatched TV Series",
      {{"type", "equals", "tv"}, {"is_completed", "equals", false}}, 3, "", QColor(),
      themeColor(ColorRole::Error), "Not started  \u2022  S{latest} Aired");
  add("rule_unstarted_reading", "Unstarted Reading",
      {{"type", "equals", "book"}, {"is_completed", "equals", false}}, 3, "", QColor(),
      CommonUi::themeColor(CommonUi::ColorRole::Teal), "{creator}  \u2022  Not started");
  add("rule_unstarted_manga", "Unstarted Manga / Light Novel",
      {{"type", "equals", "manga"}, {"is_completed", "equals", false}}, 3, "", QColor(),
      CommonUi::themeColor(CommonUi::ColorRole::Teal), "{creator}  \u2022  Not started");
  add("rule_unstarted_novel", "Unstarted Light Novel",
      {{"type", "equals", "novel"}, {"is_completed", "equals", false}}, 3, "", QColor(),
      CommonUi::themeColor(CommonUi::ColorRole::Teal), "{creator}  \u2022  Not started");
  add("rule_unplayed_game", "Unplayed Game",
      {{"type", "equals", "game"}, {"is_completed", "equals", false}}, 3, "GAME",
      themeColor(ColorRole::Accent), themeColor(ColorRole::Accent),
      "{creator}  \u2022  Not played");
  add("rule_completed", "Completed / Finished", {{"is_completed", "equals", true}}, 4, "COMPLETED",
      QColor(), QColor(), "Finished");

  return list;
}

void RuleEngine::resetToDefaults() {
  m_rules = defaultRules();
  emit rulesChanged();
}

QList<WatchlistRule> RuleEngine::rules() const {
  return m_rules;
}

void RuleEngine::setRules(const QList<WatchlistRule> &rules) {
  m_rules = rules;
  emit rulesChanged();
}

QString RuleEngine::validateRule(const WatchlistRule &rule, bool isFinalRule) {
  if (rule.name.trimmed().isEmpty()) {
    return "Rule name must not be empty.";
  }
  // Must mirror load(): an unconditional rule matches every item, so it may only
  // stand last. Without this the builder wrote a rule the next launch dropped,
  // and the badge it was written for was silently gone.
  if (rule.conditions.isEmpty() && !isFinalRule) {
    return "An unconditional rule can only be the last one: it would match every item "
           "and shadow every rule below it.";
  }
  auto checkBraces = [](const QString &s, const QString &fieldName) -> QString {
    int count = 0;
    for (const QChar &ch : s) {
      if (ch == '{')
        count++;
      else if (ch == '}')
        count--;
      if (count < 0)
        return QString("Unmatched closing brace '}' in %1.").arg(fieldName);
    }
    if (count > 0)
      return QString("Unclosed opening brace '{' in %1.").arg(fieldName);
    return QString();
  };
  auto checkPlaceholders = [](const QString &text, const QString &fieldName) -> QString {
    static const QRegularExpression tokenPattern(QStringLiteral("\\{([A-Za-z_][A-Za-z0-9_]*)\\}"));
    auto matches = tokenPattern.globalMatch(text);
    while (matches.hasNext()) {
      const QString token = matches.next().captured(0);
      if (!RuleSchema::placeholder(token)) {
        return QString("Unknown placeholder '%1' in %2.").arg(token, fieldName);
      }
    }
    return QString();
  };
  QString err = checkBraces(rule.subtitleTemplate, "subtitle template");
  if (!err.isEmpty())
    return err;
  err = checkPlaceholders(rule.subtitleTemplate, "subtitle template");
  if (!err.isEmpty())
    return err;
  err = checkBraces(rule.badgeText, "badge text");
  if (!err.isEmpty())
    return err;
  err = checkPlaceholders(rule.badgeText, "badge text");
  if (!err.isEmpty())
    return err;

  for (const auto &c : rule.conditions) {
    if (c.field.trimmed().isEmpty()) {
      return "Condition field cannot be empty.";
    }
    const RuleSchema::FieldSpec *fieldSpec = RuleSchema::field(c.field);
    if (!fieldSpec) {
      return QString("Unknown condition field '%1'.").arg(c.field);
    }
    const RuleSchema::OperatorSpec *operatorSpec = RuleSchema::op(c.op);
    if (!operatorSpec) {
      return QString("Unknown condition operator '%1'.").arg(c.op);
    }
    if (!RuleSchema::operatorApplies(fieldSpec->type, operatorSpec->name)) {
      return QString("Operator '%1' does not apply to field '%2'.")
          .arg(operatorSpec->name, fieldSpec->name);
    }
  }
  return QString();
}

RuleEngine::EvaluationResult RuleEngine::evaluate(const MediaItem &show,
                                                 const QDateTime &lastPlayed,
                                                 const QDateTime &now) const {
  for (const auto &rule : m_rules) {
    if (rule.matches(show, lastPlayed, now)) {
      EvaluationResult res;
      res.priority = rule.priority;
      res.sortRank = rule.sortRank;
      res.badgeText = rule.formatBadge(show, lastPlayed, now);
      const QColor accent = rule.badgeColor.isValid() ? rule.badgeColor : rule.stripeColor;
      res.badgeColor = accent;
      res.stripeColor = accent;
      res.subtitle = rule.formatSubtitle(show, lastPlayed, now);
      return res;
    }
  }

  EvaluationResult fallback;
  fallback.priority = show.priority();
  return fallback;
}

std::optional<RuleEngine::EvaluationResult> RuleEngine::evaluateDerived(
    const MediaItem &show) const {
  if (!show.hasDerivedEvaluation || show.derivedRuleId.isEmpty()) {
    return std::nullopt;
  }
  for (const auto &rule : m_rules) {
    if (rule.id != show.derivedRuleId) {
      continue;
    }
    EvaluationResult res;
    res.priority = show.derivedPriority;
    res.sortRank = show.derivedSortRank;
    res.badgeText = show.derivedBadgeText;
    const QColor accent = rule.badgeColor.isValid() ? rule.badgeColor : rule.stripeColor;
    res.badgeColor = accent;
    res.stripeColor = accent;
    res.subtitle = show.derivedSubtitle;
    return res;
  }
  return std::nullopt;
}

bool RuleEngine::load(const QString &filePath) {
  const QString targetPath = filePath.isEmpty() ? defaultRulesFilePath() : filePath;
  m_customFilePath = targetPath;
  m_loadProblems.clear();
  const QFileInfo targetInfo(targetPath);
  m_savedRulesFileExists = targetInfo.exists() || targetInfo.isSymLink();
  const auto keepCurrentAsBaseline = [this, &targetPath]() {
    m_savedRules = m_rules;
    m_savedRulesPath = targetPath;
  };

  QFile file(targetPath);
  if (!file.open(QIODevice::ReadOnly)) {
    if (m_savedRulesFileExists) {
      m_loadProblems.append(QStringLiteral("Could not read the rules file."));
    }
    keepCurrentAsBaseline();
    return false;
  }
  const QByteArray data = file.readAll();
  file.close();

  const QJsonDocument doc = QJsonDocument::fromJson(data);
  if (!doc.isObject()) {
    m_loadProblems.append(QStringLiteral("The rules file is not a JSON object."));
    keepCurrentAsBaseline();
    return false;
  }

  const QJsonObject root = doc.object();
  if (CommonUi::JsonStore::dataRevision(root) > kRulesRevision) {
    m_loadProblems.append(QStringLiteral("The rules file was written by a newer build."));
  }
  const QJsonValue rulesValue = root.value(QStringLiteral("rules"));
  if (!rulesValue.isArray()) {
    m_loadProblems.append(QStringLiteral("The rules member is missing or is not an array."));
    keepCurrentAsBaseline();
    return false;
  }
  const QJsonArray arr = rulesValue.toArray();
  if (arr.isEmpty()) {
    m_loadProblems.append(QStringLiteral("The rules array is empty."));
    keepCurrentAsBaseline();
    return false;
  }

  // Validate loaded rules before evaluation: invalid conditions can never
  // match, while an unconditional rule is only safe as the final fallback.
  QList<WatchlistRule> parsed;
  QList<int> sourceIndex;
  for (int i = 0; i < arr.size(); ++i) {
    if (arr.at(i).isObject()) {
      parsed.append(WatchlistRule::fromJsonObject(arr.at(i).toObject()));
      sourceIndex.append(i);
    }
  }

  QList<WatchlistRule> loaded;
  QStringList problems = m_loadProblems;
  for (int i = 0; i < parsed.size(); ++i) {
    const WatchlistRule &rule = parsed.at(i);
    const QString label = rule.name.trimmed().isEmpty()
                              ? QString("rule #%1").arg(sourceIndex.at(i))
                              : rule.name;
    const QString problem = validateRule(rule, i == parsed.size() - 1);
    if (!problem.isEmpty()) {
      problems.append(QString("%1: %2").arg(label, problem));
      continue;
    }
    loaded.append(rule);
  }

  if (!problems.isEmpty()) {
    qWarning().noquote() << "Watchlist rules: ignoring" << problems.size()
                         << "unusable rule(s) from" << targetPath;
    for (const QString &problem : problems) {
      qWarning().noquote() << "  -" << problem;
    }
  }
  m_loadProblems = problems;

  if (!loaded.isEmpty()) {
    m_rules = std::move(loaded);
    m_savedRules = m_rules;
    m_savedRulesPath = targetPath;
    m_savedRulesFileExists = true;
    emit rulesChanged();
    return true;
  }
  keepCurrentAsBaseline();
  return false;
}

bool RuleEngine::save(const QString &filePath) {
  return saveRules(m_rules, filePath);
}

bool RuleEngine::saveRules(const QList<WatchlistRule> &rules, const QString &filePath) {
  const QString targetPath =
      filePath.isEmpty() ? (m_customFilePath.isEmpty() ? defaultRulesFilePath() : m_customFilePath)
                         : filePath;

  if (rules.isEmpty()) {
    return false;
  }

  const bool sameLoadedPath = targetPath == m_savedRulesPath;
  QJsonArray arr;
  for (const auto &r : rules) {
    arr.append(r.toJsonObject());
  }

  const auto outcome = WatchlistPersistence::saveVersioned(
      targetPath, kRulesRevision, sameLoadedPath, m_savedRulesFileExists,
      rules == m_savedRules, /*missingIsUnchanged=*/true,
      [this, sameLoadedPath](const QJsonObject &root) {
        if (!root.isEmpty()) {
          QList<WatchlistRule> currentRules;
          if (!readEditableRules(root, &currentRules)) {
            return false;
          }
          if (sameLoadedPath && m_savedRulesFileExists && currentRules != m_savedRules) {
            return false;
          }
          return true;
        }
        // Another process removed the file after it was loaded. Do not
        // recreate it from a stale editor view.
        return !(sameLoadedPath && m_savedRulesFileExists && !m_savedRules.isEmpty());
      },
      [&arr](QJsonObject &root) { root.insert(QStringLiteral("rules"), arr); });
  if (outcome == WatchlistPersistence::SaveOutcome::Refused) {
    return false;
  }

  const bool changed = m_rules != rules;
  m_rules = rules;
  m_savedRules = rules;
  m_savedRulesPath = targetPath;
  m_savedRulesFileExists = true;
  if (changed) {
    emit rulesChanged();
  }
  return true;
}
