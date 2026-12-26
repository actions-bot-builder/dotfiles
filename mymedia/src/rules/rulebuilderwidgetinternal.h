#pragma once

#include "rules/rulebuilderwidget.h"
#include "app/styles.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include <common-qt/color_swatch_button.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/icons.h>
#include <common-qt/template_completer.h>
#include <common-qt/small_button.h>
#include <common-qt/snapshot_undo_command.h>
#include <common-qt/splitter.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/table_widget.h>
#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QAbstractListModel>


// Preview model and syntax highlighter for rule expressions.

class RulePreviewModel final : public QAbstractListModel {
public:
  explicit RulePreviewModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

  void setSample(const MediaItem &item, const WatchlistRule &rule) {
    m_item = item;
    m_subtitle = rule.formatSubtitle(item);
    m_badge = rule.formatBadge(item);
    const QColor accent = rule.badgeColor.isValid() ? rule.badgeColor : rule.stripeColor;
    m_badgeColor = accent;
    m_stripeColor = accent;
    m_priority = rule.priority;
    if (m_hasRow) {
      emit dataChanged(index(0), index(0));
    } else {
      beginResetModel();
      m_hasRow = true;
      endResetModel();
    }
  }

  void clear() {
    if (!m_hasRow) {
      return;
    }
    beginResetModel();
    m_hasRow = false;
    endResetModel();
  }

  int rowCount(const QModelIndex &parent = QModelIndex()) const override {
    return m_hasRow && !parent.isValid() ? 1 : 0;
  }

  QVariant data(const QModelIndex &index, int role) const override {
    if (!m_hasRow || !index.isValid()) {
      return {};
    }
    switch (role) {
    case WatchlistModel::ImdbIdRole:
      return QStringLiteral("tt_preview");
    case WatchlistModel::TitleRole:
      return m_item.title;
    case WatchlistModel::TypeRole:
      return QStringLiteral("tv");
    case WatchlistModel::PriorityRole:
      return m_priority;
    case WatchlistModel::EvaluationSubtitleRole:
      return m_subtitle;
    case WatchlistModel::EvaluationBadgeRole:
      return m_badge;
    case WatchlistModel::EvaluationBadgeColorRole:
      return m_badgeColor;
    case WatchlistModel::EvaluationStripeColorRole:
      return m_stripeColor;
    default:
      return {};
    }
  }

private:
  MediaItem m_item;
  QString m_subtitle;
  QString m_badge;
  QColor m_badgeColor;
  QColor m_stripeColor;
  int m_priority = 4;
  bool m_hasRow = false;
};

namespace rulebuilder_detail {


/// Cell widgets fill their table row, so neighbouring rows' frames touch. A
/// 2px top and bottom margin gives 4px of air between rows.
inline void padConditionRowCell(QWidget *cell) {
  if (cell) {
    cell->setContentsMargins(0, CommonUi::scalePx(CommonUi::Spacing::Xxs), 0,
                             CommonUi::scalePx(CommonUi::Spacing::Xxs));
  }
}


/// Field names in the order the conditions table offers them: alphabetical,
/// from the same registry evaluate() and validateRule() use.
inline QStringList sortedFieldNames() {
  QStringList names = RuleSchema::fieldNames();
  std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) {
    return QString::compare(a, b, Qt::CaseInsensitive) < 0;
  });
  return names;
}

/// Value a condition cell currently holds, regardless of which editor type it
/// uses, so the value survives a field that changes the editor type.
inline QJsonValue conditionValueFromWidget(const QWidget *widget) {
  if (const auto *check = qobject_cast<const QCheckBox *>(widget)) {
    return check->isChecked();
  }
  if (const auto *edit = qobject_cast<const QLineEdit *>(widget)) {
    return edit->text().trimmed();
  }
  return {};
}

/// Text a value editor should start with: booleans read as true/false.
inline QString conditionValueText(const QJsonValue &value) {
  if (value.isBool()) {
    return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  }
  if (value.isDouble()) {
    return QString::number(value.toInt());
  }
  return value.toString();
}

/// Checkbox state for `value`; text values that spell true/false are honoured
/// so switching an existing condition to a boolean field keeps its meaning.
inline bool conditionValueChecked(const QJsonValue &value) {
  if (value.isBool()) {
    return value.toBool();
  }
  if (value.isString()) {
    return value.toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
  }
  if (value.isDouble()) {
    return value.toInt() != 0;
  }
  return false;
}


inline QString quoted(const QString &text) {
  return QStringLiteral("\"%1\"").arg(text);
}

inline QString describeValue(const QJsonValue &value) {
  if (value.isBool()) {
    return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  }
  if (value.isDouble()) {
    return QString::number(value.toDouble(), 'g', 15);
  }
  if (value.isString()) {
    return quoted(value.toString());
  }
  if (value.isArray()) {
    QStringList elements;
    for (const QJsonValue &element : value.toArray()) {
      elements.append(describeValue(element));
    }
    return QStringLiteral("[%1]").arg(elements.join(QStringLiteral(", ")));
  }
  return QStringLiteral("null");
}

inline QString describeCondition(const RuleCondition &condition) {
  return QStringLiteral("%1 %2 %3")
      .arg(condition.field, condition.op, describeValue(condition.value));
}

inline QString describeColor(const QColor &color) {
  return color.alpha() == 255 ? color.name() : color.name(QColor::HexArgb);
}

/// A newly added rule in full, so the diff shows everything that will be
/// written rather than only its name.
inline QString describeRule(const WatchlistRule &rule, const QString &indent) {
  QStringList lines;
  lines << indent + QStringLiteral("id: %1").arg(rule.id);
  lines << indent + QStringLiteral("priority: %1").arg(rule.priority);
  lines << indent + QStringLiteral("badge_text: %1").arg(quoted(rule.badgeText));
  lines << indent + QStringLiteral("badge_color: %1").arg(describeColor(rule.badgeColor));
  lines << indent + QStringLiteral("stripe_color: %1").arg(describeColor(rule.stripeColor));
  lines << indent + QStringLiteral("subtitle_template: %1").arg(quoted(rule.subtitleTemplate));
  if (rule.conditions.isEmpty()) {
    lines << indent + QStringLiteral("conditions: (none)");
  } else {
    lines << indent + QStringLiteral("conditions:");
    for (const RuleCondition &condition : rule.conditions) {
      lines << indent + QStringLiteral("  %1").arg(describeCondition(condition));
    }
  }
  return lines.join(QLatin1Char('\n'));
}

inline QString fieldChange(const char *field, const QString &before, const QString &after) {
  return QStringLiteral("    %1: %2 \u2192 %3").arg(QString::fromLatin1(field), before, after);
}

/// Condition order has no meaning inside a rule (they are ANDed), so this is a
/// multiset diff: editing a value shows one removed and one added line instead
/// of shifting every later condition.
inline QStringList conditionChanges(const WatchlistRule &before, const WatchlistRule &after) {
  QHash<QString, int> counts;
  for (const RuleCondition &condition : before.conditions) {
    ++counts[describeCondition(condition)];
  }

  QStringList added;
  for (const RuleCondition &condition : after.conditions) {
    const QString description = describeCondition(condition);
    if (auto it = counts.find(description); it != counts.end() && it.value() > 0) {
      --it.value();
    } else {
      added.append(description);
    }
  }

  QStringList removed;
  for (const RuleCondition &condition : before.conditions) {
    const QString description = describeCondition(condition);
    if (auto it = counts.find(description); it != counts.end() && it.value() > 0) {
      --it.value();
      removed.append(description);
    }
  }

  QStringList lines;
  for (const QString &description : removed) {
    lines << QStringLiteral("    - condition: %1").arg(description);
  }
  for (const QString &description : added) {
    lines << QStringLiteral("    + condition: %1").arg(description);
  }
  return lines;
}

/// Colours the review by line kind: added, removed, or modified. The text
/// itself stays plain so copying the diff out is unchanged.
class RuleDiffHighlighter : public QSyntaxHighlighter {
public:
  explicit RuleDiffHighlighter(QTextDocument *document) : QSyntaxHighlighter(document) {}

protected:
  void highlightBlock(const QString &text) override {
    const QString trimmed = text.trimmed();
    CommonUi::ColorRole role = CommonUi::ColorRole::PrimaryText;
    if (trimmed.startsWith(QLatin1Char('+'))) {
      role = CommonUi::ColorRole::SuccessText;
    } else if (trimmed.startsWith(QLatin1Char('-'))) {
      role = CommonUi::ColorRole::ErrorText;
    } else if (trimmed.startsWith(QLatin1Char('~'))) {
      role = CommonUi::ColorRole::WarningText;
    } else {
      return;
    }

    QTextCharFormat format;
    format.setForeground(CommonUi::themeColor(role));
    if (!text.startsWith(QLatin1Char(' '))) {
      format.setFontWeight(QFont::DemiBold);
    }
    setFormat(0, text.size(), format);
  }
};

inline QString rulesDiff(const QList<WatchlistRule> &before, const QList<WatchlistRule> &after) {
  QHash<QString, int> positions;
  for (int i = 0; i < before.size(); ++i) {
    positions.insert(before.at(i).id, i);
  }

  QStringList blocks;
  QSet<QString> presentAfter;
  for (int i = 0; i < after.size(); ++i) {
    const WatchlistRule &rule = after.at(i);
    presentAfter.insert(rule.id);
    const auto position = positions.constFind(rule.id);
    if (position == positions.cend()) {
      blocks.append(QStringLiteral("+ Added rule %1 at position %2\n%3")
                        .arg(quoted(rule.name))
                        .arg(i + 1)
                        .arg(describeRule(rule, QStringLiteral("    "))));
      continue;
    }

    const WatchlistRule &previous = before.at(position.value());
    QStringList lines;
    if (previous.name != rule.name) {
      lines.append(fieldChange("name", quoted(previous.name), quoted(rule.name)));
    }
    if (previous.priority != rule.priority) {
      lines.append(fieldChange("priority", QString::number(previous.priority),
                               QString::number(rule.priority)));
    }
    if (previous.badgeText != rule.badgeText) {
      lines.append(fieldChange("badge_text", quoted(previous.badgeText), quoted(rule.badgeText)));
    }
    if (previous.badgeColor != rule.badgeColor) {
      lines.append(fieldChange("badge_color", describeColor(previous.badgeColor),
                               describeColor(rule.badgeColor)));
    }
    if (previous.stripeColor != rule.stripeColor) {
      lines.append(fieldChange("stripe_color", describeColor(previous.stripeColor),
                               describeColor(rule.stripeColor)));
    }
    if (previous.subtitleTemplate != rule.subtitleTemplate) {
      lines.append(fieldChange("subtitle_template", quoted(previous.subtitleTemplate),
                               quoted(rule.subtitleTemplate)));
    }
    lines << conditionChanges(previous, rule);

    const int previousPosition = position.value();
    if (lines.isEmpty() && previousPosition == i) {
      continue;
    }
    const QString where = previousPosition == i
                              ? QString::number(i + 1)
                              : QStringLiteral("%1 \u2192 %2").arg(previousPosition + 1).arg(i + 1);
    QString block = QStringLiteral("~ Rule %1 (#%2)").arg(quoted(rule.name), where);
    if (!lines.isEmpty()) {
      block += QLatin1Char('\n') + lines.join(QLatin1Char('\n'));
    }
    blocks.append(block);
  }

  for (int i = 0; i < before.size(); ++i) {
    if (!presentAfter.contains(before.at(i).id)) {
      blocks.append(
          QStringLiteral("- Deleted rule %1 (was #%2)").arg(quoted(before.at(i).name)).arg(i + 1));
    }
  }

  return blocks.join(QStringLiteral("\n\n"));
}


} // namespace rulebuilder_detail
