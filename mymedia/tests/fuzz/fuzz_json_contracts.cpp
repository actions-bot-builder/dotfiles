// Fuzzes JSON parsing and model round trips used by MyMedia's API contracts.

#include "core/models.h"
#include "media/playback/playbackresolver.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "watchorder/watchordermodels.h"
#include "rules/watchlistrule.h"

#include "fuzz_sandbox.h"

#include <common-qt/widgets.h>

namespace {

void ensureQtApp() { FuzzSandbox::ensureQtApp(); }

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  if (size > 1024 * 1024) {
    return 0;
  }
  ensureQtApp();

  const QByteArray bytes(reinterpret_cast<const char *>(data), static_cast<qsizetype>(size));
  const QString text = QString::fromUtf8(bytes);
  const QJsonDocument doc = QJsonDocument::fromJson(bytes);

  const QList<MediaChapter> chapters = PlaybackResolver::parseChaptersJson(bytes);
  Q_UNUSED(PlaybackResolver::parseDurationJson(bytes));
  Q_UNUSED(PlaybackResolver::isInsideCreditsChapter(chapters, static_cast<double>(size)));
  Q_UNUSED(PlaybackResolver::isInsideCreditsChapter(chapters, 0.0));

  Q_UNUSED(parseSeriesGraphShowId(text));

  Q_UNUSED(watchOrderSectionFromKey(text));

  if (doc.isObject()) {
    MediaItem item = MediaItem::fromJsonObject(doc.object());
    const QJsonObject roundTripped = item.toJsonObject();
    MediaItem reloaded = MediaItem::fromJsonObject(roundTripped);
    if (reloaded.toJsonObject() != roundTripped) {
      __builtin_trap();
    }
    Q_UNUSED(reloaded.priority());
    Q_UNUSED(reloaded.hasNewSeason());
    Q_UNUSED(reloaded.hasTrackedSeasonAired());
    Q_UNUSED(reloaded.hasUnacknowledgedPremiere());
    Q_UNUSED(reloaded.isCompleted());
    Q_UNUSED(reloaded.isInProgress());
    Q_UNUSED(reloaded.progressSummary());
    Q_UNUSED(reloaded.providerUrl());

    const WatchlistRule rule = WatchlistRule::fromJsonObject(doc.object());
    const QJsonObject ruleJson = rule.toJsonObject();
    const WatchlistRule reloadedRule = WatchlistRule::fromJsonObject(ruleJson);
    if (reloadedRule.toJsonObject() != ruleJson) {
      __builtin_trap();
    }
    Q_UNUSED(RuleEngine::validateRule(reloadedRule, false));
    Q_UNUSED(RuleEngine::validateRule(reloadedRule, true));
    Q_UNUSED(reloadedRule.matches(item));
    Q_UNUSED(reloadedRule.formatSubtitle(item));
    Q_UNUSED(reloadedRule.formatBadge(item));

    const RuleCondition cond = RuleCondition::fromJsonObject(doc.object());
    const QJsonObject conditionJson = cond.toJsonObject();
    if (RuleCondition::fromJsonObject(conditionJson).toJsonObject() != conditionJson) {
      __builtin_trap();
    }
    Q_UNUSED(cond.evaluate(item));
  }

  return 0;
}
