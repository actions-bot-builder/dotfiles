#pragma once

#include "core/models.h"

#include <QColor>
#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <functional>

/// Single source of truth for the rule DSL: the rule builder populates its
/// combo boxes from here and evaluate() reads values through the same records,
/// so a field cannot exist in one place and be missing from the other. Add a
/// field by adding one entry to RuleSchema::fields().
namespace RuleSchema {

enum class FieldType { Boolean, Integer, Text, Tags };

struct FieldSpec {
  QString name;
  /// One-line explanation shown under the name in the rule builder; required
  /// so a new field cannot be registered without describing it to the user.
  QString description;
  FieldType type;
  /// Resolves the field's current value for an item. evaluate() dispatches on
  /// `type`, so adding a field never requires touching the evaluator. `now` is
  /// the instant the evaluation is about: tests pass a fixed one instead of
  /// depending on the wall clock.
  std::function<QVariant(const MediaItem &, const QDateTime &lastPlayed,
                         const QDateTime &now)>
      read;
};

enum class Operator {
  Equals,
  NotEquals,
  GreaterThan,
  GreaterEquals,
  LessThan,
  LessEquals,
  Contains,
  NotContains
};

struct OperatorSpec {
  Operator op;
  QString name;
  /// Persisted spellings this operator also accepts (e.g. "==", ">").
  QStringList aliases;
};

struct PlaceholderSpec {
  /// Token as written in templates, braces included: "{title}".
  QString token;
  QString description;
  std::function<QString(const MediaItem &, const QDateTime &lastPlayed)> read;
};

const QList<FieldSpec> &fields();
const QList<OperatorSpec> &operators();
const QList<PlaceholderSpec> &placeholders();

const FieldSpec *field(const QString &name);
const OperatorSpec *op(const QString &name);
const PlaceholderSpec *placeholder(const QString &token);

QStringList fieldNames();
QStringList operatorNames();
QStringList placeholderTokens();

/// Operators the builder should offer for `fieldName`; every registered
/// operator for an unknown field, so legacy rules stay visible and validation
/// can report the problem instead of silently rewriting it.
QStringList operatorNamesFor(const QString &fieldName);
bool operatorApplies(FieldType type, const QString &operatorName);

}
struct RuleCondition {
  /// Names come from RuleSchema::fieldNames(); operators from
  /// RuleSchema::operatorNames().
  QString field;
  QString op;
  QJsonValue value;

  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields = std::tuple{field("field", &RuleCondition::field, false),
                                          field("op", &RuleCondition::op, false),
                                          field("value", &RuleCondition::value, false)};
    return fields;
  }

  bool evaluate(const MediaItem &show, const QDateTime &lastPlayed = QDateTime(),
                const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
  QJsonObject toJsonObject() const;
  static RuleCondition fromJsonObject(const QJsonObject &obj);
};

inline bool operator==(const RuleCondition &a, const RuleCondition &b) {
  return a.field == b.field && a.op == b.op && a.value == b.value;
}

struct WatchlistRule {
  QString id;
  QString name;
  QList<RuleCondition> conditions;
  int priority = 4;
  /// Tie-break inside one priority tier. Rules that share a priority sort by
  /// this rank before the list's normal ordering, so tiers such as WATCHING
  /// can place "(Backlog)" ahead of "(stale)" ahead of BACKLOG even though all
  /// three share the priority. 0 keeps the previous behaviour (no tie-break).
  int sortRank = 0;
  QString badgeText;
  QColor badgeColor;
  QColor stripeColor;
  QString subtitleTemplate;

  // DATA CONTRACT: on-disk names in watchlist_rules.json, conditions[] included.
  // Renaming or dropping one silently discards that part of the user's rules on
  // the next save; additive only.
  static const auto &jsonFields() {
    using CommonUi::JsonMapping::field;
    static const auto fields =
        std::tuple{field("id", &WatchlistRule::id, false),
                   field("name", &WatchlistRule::name, false),
                   field("priority", &WatchlistRule::priority),
                   field("sort_rank", &WatchlistRule::sortRank, false),
                   field("badge_text", &WatchlistRule::badgeText),
                   field("badge_color", &WatchlistRule::badgeColor),
                   field("stripe_color", &WatchlistRule::stripeColor),
                   field("subtitle_template", &WatchlistRule::subtitleTemplate)};
    return fields;
  }

  bool matches(const MediaItem &show, const QDateTime &lastPlayed = QDateTime(),
               const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
  QString formatSubtitle(const MediaItem &show, const QDateTime &lastPlayed = QDateTime(),
                         const QDateTime &now = QDateTime::currentDateTimeUtc()) const;
  QString formatBadge(const MediaItem &show, const QDateTime &lastPlayed = QDateTime(),
                      const QDateTime &now = QDateTime::currentDateTimeUtc()) const;

  QJsonObject toJsonObject() const;
  static WatchlistRule fromJsonObject(const QJsonObject &obj);
};

inline bool operator==(const WatchlistRule &a, const WatchlistRule &b) {
  return a.id == b.id && a.name == b.name && a.priority == b.priority &&
         a.sortRank == b.sortRank && a.badgeText == b.badgeText &&
         a.badgeColor == b.badgeColor &&
         a.stripeColor == b.stripeColor && a.subtitleTemplate == b.subtitleTemplate &&
         a.conditions == b.conditions;
}

class RuleEngine : public QObject {
  Q_OBJECT
public:
  static RuleEngine &instance();

  struct EvaluationResult {
    int priority = 4;
    /// The matched rule's tie-break inside its priority tier (see
    /// WatchlistRule::sortRank); 0 when no rule set one.
    int sortRank = 0;
    QString badgeText;
    QColor badgeColor;
    QColor stripeColor;
    QString subtitle;
  };

  bool load(const QString &filePath = QString());
  bool save(const QString &filePath = QString());
  bool saveRules(const QList<WatchlistRule> &rules, const QString &filePath = QString());
  void resetToDefaults();

  /// `lastPlayed` comes from the owner that knows it (the watchlist model), so
  /// two models cannot change each other's rules. `now` is injectable so tests
  /// do not depend on the calendar.
  EvaluationResult evaluate(
      const MediaItem &show, const QDateTime &lastPlayed = QDateTime(),
      const QDateTime &now = QDateTime::currentDateTimeUtc()) const;

  /// Builds the evaluation result from the daemon's derived fields when the
  /// rule id is still present locally (for theme-aware colors). Returns nullopt
  /// when the item has no derived result or the rule was removed/changed since
  /// the response, so callers fall back to local evaluation.
  std::optional<EvaluationResult> evaluateDerived(const MediaItem &show) const;

  QList<WatchlistRule> rules() const;
  void setRules(const QList<WatchlistRule> &rules);

  /// Rules dropped by the last load() because the evaluator could not honour
  /// them (unknown field/operator, bad placeholder, or a non-final rule that
  /// would match every item). Empty when the file was fully usable.
  QStringList loadProblems() const { return m_loadProblems; }

  static QString defaultRulesFilePath();
  /// Empty when the rule can be evaluated. `isFinalRule` decides whether an empty
  /// condition list is allowed: unconditional rules match every item, so load()
  /// only honours one as the final fallback. Checking that here as well keeps the
  /// builder from saving a rule the next launch would silently drop.
  [[nodiscard]] static QString validateRule(const WatchlistRule &rule, bool isFinalRule = true);

signals:
  void rulesChanged();

private:
  explicit RuleEngine(QObject *parent = nullptr);
  QList<WatchlistRule> defaultRules() const;

  mutable  QList<WatchlistRule> m_rules;
  QList<WatchlistRule> m_savedRules;
  QString m_savedRulesPath;
  bool m_savedRulesFileExists = false;
  QStringList m_loadProblems;
  QString m_customFilePath;
};
