#pragma once

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QRect>
#include <QRegularExpression>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace CommonUi {
namespace Text {


struct HighlightSpan {
  int start = 0;
  int length = 0;
  bool operator==(const HighlightSpan &other) const {
    return start == other.start && length == other.length;
  }
};

/// One thing to paint highlighted: a literal word or, when `regex` is set, a
/// regular expression. `caseSensitive` applies to literal terms; a regex
/// carries its own pattern options.
struct HighlightTerm {
  QString text;
  bool caseSensitive = false;
  QRegularExpression regex;
  bool operator==(const HighlightTerm &other) const {
    return text == other.text && caseSensitive == other.caseSensitive &&
           regex.pattern() == other.regex.pattern() &&
           regex.patternOptions() == other.regex.patternOptions();
  }
  /// True when this term paints regex matches instead of literal occurrences.
  bool usesRegex() const { return !regex.pattern().isEmpty() && regex.isValid(); }
};

/// Plain text from an HTML synopsis; a string with no markup is returned
/// trimmed and untouched.
QString stripHtml(const QString &html);

/// Keeps the longest grapheme-safe prefix that fits with a single ellipsis.
/// Returns the original text when it fits, or empty when even the ellipsis does not.
QString elideRight(const QString &text, const QFont &font, int width);

/// Short count for a dense meta row: "945", "13K", "1M". Rounds to whole
/// thousands and millions; a negative count is treated as zero.
QString compactCount(qint64 count);

/// Short byte size: "512 B", "1.5 KiB", "2.0 GiB". Two decimals above a MiB,
/// one below it; a negative size is treated as zero.
QString compactSize(qint64 bytes);

/// Clock text for a playback position: "7:05", or "1:02:03" past an hour.
/// A non-positive count is "0:00".
QString formatClockSeconds(qint64 seconds);

/// Lower-cased letters and digits only, for tolerant title comparison.
QString alphanumericKey(const QString &value);

/// Lower-cased words with every non-alphanumeric character split out.
QStringList sanitizedWords(const QString &value);

/// Whether `candidate` starts with every word of `titleWords`.
bool startsWithTitleWords(const QString &candidate, const QStringList &titleWords);

/// Fuzzy comparison of a provider title against a folder or file name, so
/// "Show Name (2024) [1080p]" matches "Show Name".
bool nameMatchesTitle(const QString &candidate, const QString &title);

/// Movie-aware comparison: "Example Movie Part Two" is a different film from "Example Movie", so
/// a numbered entry only matches a title carrying the same number. "Part Two"
/// and "Part 2" both compare as "2", and a trailing short number ("Example Movie 2")
/// counts too. Series matching keeps using nameMatchesTitle().
bool movieNameMatchesTitle(const QString &candidate, const QString &title);

/// Finds every occurrence of the terms in text, sorted by position.
/// Overlapping and adjacent matches are merged into one span.
QVector<HighlightSpan> findHighlightSpans(const QString &text, const QStringList &terms);
QVector<HighlightSpan> findHighlightSpans(const QString &text,
                                          const QVector<HighlightTerm> &terms);

/// Draws text inside rect with alignment, painting each occurrence of a term
/// with highlightBg (default yellow) and highlightTextColor (default black).
/// Text outside the matches keeps defaultTextColor.
void drawHighlightedText(
    QPainter *painter, const QRect &rect, int alignment,
    const QString &text, const QStringList &terms,
    const QColor &defaultTextColor,
    const QColor &highlightBg = QColor(255, 235, 59),
    const QColor &highlightTextColor = Qt::black);
void drawHighlightedText(
    QPainter *painter, const QRect &rect, int alignment,
    const QString &text, const QVector<HighlightTerm> &terms,
    const QColor &defaultTextColor,
    const QColor &highlightBg = QColor(255, 235, 59),
    const QColor &highlightTextColor = Qt::black);

} }