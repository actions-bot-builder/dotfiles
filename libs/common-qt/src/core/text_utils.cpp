#include <common-qt/text_utils.h>

#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QTextDocumentFragment>
#include <QFontMetricsF>

#include <algorithm>
#include <array>
#include <QStringView>

namespace CommonUi {
namespace Text {

QString stripHtml(const QString &html) {
  if (html.isEmpty()) {
    return {};
  }
  if (html.contains(QLatin1Char('<')) || html.contains(QLatin1Char('&'))) {
    return QTextDocumentFragment::fromHtml(html).toPlainText().trimmed();
  }
  return html.trimmed();
}

QString elideRight(const QString &text, const QFont &font, int width) {
  if (text.isEmpty() || width <= 0) {
    return {};
  }

  const QFontMetricsF metrics(font);
  if (metrics.horizontalAdvance(text) <= width) {
    return text;
  }

  const QString ellipsis(QChar(0x2026));
  if (metrics.horizontalAdvance(ellipsis) > width) {
    return {};
  }

  QTextBoundaryFinder boundaries(QTextBoundaryFinder::Grapheme, text);
  int prefixLength = 0;
  int boundary = boundaries.toNextBoundary();
  while (boundary >= 0) {
    if (metrics.horizontalAdvance(text.left(boundary) + ellipsis) > width) {
      break;
    }
    prefixLength = boundary;
    boundary = boundaries.toNextBoundary();
  }
  QString prefix = text.left(prefixLength);
  while (!prefix.isEmpty() && prefix.back().isSpace()) {
    prefix.chop(1);
  }
  return prefix + ellipsis;
}

QString compactCount(qint64 count) {
  if (count < 0) {
    count = 0;
  }
  if (count >= 999500) {
    return QString::number(count / 1000000.0, 'f', 0) + QStringLiteral("M");
  }
  if (count >= 1000) {
    return QString::number(count / 1000.0, 'f', 0) + QStringLiteral("K");
  }
  return QString::number(count);
}

QString compactSize(qint64 bytes) {
  if (bytes < 0) {
    bytes = 0;
  }
  constexpr double kKiB = 1024.0;
  constexpr double kMiB = kKiB * 1024.0;
  constexpr double kGiB = kMiB * 1024.0;
  constexpr double kTiB = kGiB * 1024.0;

  if (bytes >= kTiB) {
    return QStringLiteral("%1 TiB").arg(bytes / kTiB, 0, 'f', 2);
  }
  if (bytes >= kGiB) {
    return QStringLiteral("%1 GiB").arg(bytes / kGiB, 0, 'f', 2);
  }
  if (bytes >= kMiB) {
    return QStringLiteral("%1 MiB").arg(bytes / kMiB, 0, 'f', 1);
  }
  if (bytes >= kKiB) {
    return QStringLiteral("%1 KiB").arg(bytes / kKiB, 0, 'f', 1);
  }
  return QStringLiteral("%1 B").arg(bytes);
}

QString formatClockSeconds(qint64 seconds) {
  if (seconds <= 0) {
    return QStringLiteral("0:00");
  }
  const qint64 hours = seconds / 3600;
  const qint64 minutes = (seconds % 3600) / 60;
  const qint64 remaining = seconds % 60;
  if (hours > 0) {
    return QStringLiteral("%1:%2:%3")
        .arg(hours)
        .arg(minutes, 2, 10, QLatin1Char('0'))
        .arg(remaining, 2, 10, QLatin1Char('0'));
  }
  return QStringLiteral("%1:%2")
      .arg(minutes)
      .arg(remaining, 2, 10, QLatin1Char('0'));
}

QString alphanumericKey(const QString &value) {
  const QString folded = value.toCaseFolded();
  QString key;
  key.reserve(folded.size());
  for (const QChar character : folded) {
    if (character.isLetterOrNumber()) {
      key.append(character);
    }
  }
  return key;
}

QStringList sanitizedWords(const QString &value) {
  QString sanitized = value;
  for (QChar &character : sanitized) {
    if (!character.isLetterOrNumber()) {
      character = QLatin1Char(' ');
    }
  }
  return sanitized.toCaseFolded().split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

bool startsWithTitleWords(const QString &candidate, const QStringList &titleWords) {
  const QStringList candidateWords = sanitizedWords(candidate);
  return candidateWords.size() >= titleWords.size() &&
         std::equal(titleWords.cbegin(), titleWords.cend(), candidateWords.cbegin());
}

namespace {

struct CanonicalTitleWords {
  QStringList words;
  /// The number a "Part Two"/"Part 2" phrase named, if any.
  QString partNumber;
};

struct NumberWord {
  QStringView word;
  QStringView digit;
};

/// The digit a spelled-out number stands for. Ten entries, so a linear scan is
/// cheaper than a hash lookup and the table is read-only data instead of a heap
/// allocation on first call.
constexpr std::array<NumberWord, 10> kNumberWords = {{
    {u"one", u"1"},   {u"two", u"2"},   {u"three", u"3"}, {u"four", u"4"},
    {u"five", u"5"},  {u"six", u"6"},   {u"seven", u"7"}, {u"eight", u"8"},
    {u"nine", u"9"},  {u"ten", u"10"},
}};

QStringView numberWordDigit(QStringView word) {
  const auto match = std::find_if(
      kNumberWords.cbegin(), kNumberWords.cend(),
      [word](const NumberWord &entry) { return entry.word == word; });
  return match == kNumberWords.cend() ? QStringView() : match->digit;
}

/// Lower-cased words with "part <number>" folded into the number, because a
/// numbered entry ("Example Movie Part Two") is a different film from its base title.
CanonicalTitleWords canonicalTitleWords(const QString &value) {
  CanonicalTitleWords canonical;
  const QStringList raw = sanitizedWords(value);
  canonical.words.reserve(raw.size());
  for (int index = 0; index < raw.size(); ++index) {
    const QString &word = raw.at(index);
    if (word == QLatin1String("part") && index + 1 < raw.size()) {
      const QString &next = raw.at(index + 1);
      QString number = numberWordDigit(next).toString();
      const bool shortDigits =
          next.size() <= 2 &&
          std::all_of(next.cbegin(), next.cend(), [](QChar character) {
            return character.isDigit();
          });
      if (number.isEmpty() && shortDigits) {
        number = next;
      }
      if (!number.isEmpty()) {
        canonical.words.append(number);
        canonical.partNumber = number;
        ++index;
        continue;
      }
    }
    canonical.words.append(word);
  }
  return canonical;
}

/// The entry number a film title or name carries: an explicit "Part Two", or a
/// trailing short number such as "Example Movie 2".
QString filmEntryNumber(const CanonicalTitleWords &canonical) {
  if (!canonical.partNumber.isEmpty()) {
    return canonical.partNumber;
  }
  if (canonical.words.size() > 1) {
    const QString &last = canonical.words.last();
    if (last.size() <= 2 && std::all_of(last.cbegin(), last.cend(), [](QChar character) {
          return character.isDigit();
        })) {
      return last;
    }
  }
  return {};
}

}  // namespace

bool movieNameMatchesTitle(const QString &candidate, const QString &title) {
  // Release tags live in brackets and parentheses, so drop them before the
  // entry number is read; otherwise "Example Movie 2 (2024) [2160p]" has no number left.
  static const QRegularExpression bracketedText(QStringLiteral(R"(\[[^\]]*\])"));
  static const QRegularExpression parenthesizedText(QStringLiteral(R"(\(([^()]*)\))"));
  QString cleanCandidate = candidate;
  QString cleanTitle = title;
  cleanCandidate.remove(bracketedText);
  cleanTitle.remove(bracketedText);
  cleanCandidate.remove(parenthesizedText);
  cleanTitle.remove(parenthesizedText);
  const CanonicalTitleWords candidateWords = canonicalTitleWords(cleanCandidate);
  const CanonicalTitleWords titleWords = canonicalTitleWords(cleanTitle);
  if (filmEntryNumber(candidateWords) != filmEntryNumber(titleWords)) {
    return false;
  }
  return nameMatchesTitle(candidateWords.words.join(QLatin1Char(' ')),
                          titleWords.words.join(QLatin1Char(' ')));
}

bool nameMatchesTitle(const QString &candidate, const QString &title) {
  static const QRegularExpression bracketedText(QStringLiteral(R"(\[[^\]]*\])"));
  static const QRegularExpression parenthesizedText(QStringLiteral(R"(\(([^()]*)\))"));
  QString cleanCandidate = candidate;
  QString cleanTitle = title;
  cleanCandidate.remove(bracketedText);
  cleanTitle.remove(bracketedText);
  cleanCandidate = cleanCandidate.trimmed();
  cleanTitle = cleanTitle.trimmed();

  const QString titleKey = alphanumericKey(cleanTitle);
  const QString candidateKey = alphanumericKey(cleanCandidate);
  if (titleKey.isEmpty() || candidateKey.isEmpty()) {
    return false;
  }

  const QStringList titleWords = sanitizedWords(cleanTitle);
  if (titleWords.size() < 4) {
    QString primaryName = cleanCandidate;
    primaryName.remove(parenthesizedText);
    primaryName = primaryName.trimmed();

    const QStringList primaryWords = sanitizedWords(primaryName);
    if (!primaryWords.isEmpty()) {
      const QString firstWordKey = alphanumericKey(primaryWords.first());
      if (firstWordKey == titleKey) {
        return true;
      }
    }

    if (startsWithTitleWords(primaryName, titleWords)) {
      return true;
    }

    auto aliasMatch = parenthesizedText.globalMatch(cleanCandidate);
    while (aliasMatch.hasNext()) {
      if (startsWithTitleWords(aliasMatch.next().captured(1), titleWords)) {
        return true;
      }
    }
    return false;
  }

  if (candidateKey.contains(titleKey)) {
    return true;
  }

  if (std::all_of(titleWords.cbegin(), titleWords.cend(), [&candidateKey](const QString &token) {
        return candidateKey.contains(alphanumericKey(token));
      })) {
    return true;
  }

  static const QRegularExpression titleSeparator(QStringLiteral(R"(\s*[:–—]\s*|\s+-\s+)"));
  if (cleanTitle.contains(titleSeparator)) {
    const QString titlePrefix = cleanTitle.split(titleSeparator).first().trimmed();
    const QString prefixKey = alphanumericKey(titlePrefix);
    const QStringList prefixWords = sanitizedWords(titlePrefix);

    if (!prefixKey.isEmpty() && prefixWords.size() >= 2) {
      QString primaryCandidate = cleanCandidate;
      primaryCandidate.remove(parenthesizedText);
      primaryCandidate = primaryCandidate.trimmed();
      const QString primaryKey = alphanumericKey(primaryCandidate);

      if (primaryKey.startsWith(prefixKey) || startsWithTitleWords(primaryCandidate, prefixWords)) {
        return true;
      }

      auto aliasMatch = parenthesizedText.globalMatch(cleanCandidate);
      while (aliasMatch.hasNext()) {
        const QString alias = aliasMatch.next().captured(1);
        if (alphanumericKey(alias).startsWith(prefixKey) ||
            startsWithTitleWords(alias, prefixWords)) {
          return true;
        }
      }

      if (primaryCandidate.contains(titleSeparator)) {
        const QString candPrefix = primaryCandidate.split(titleSeparator).first().trimmed();
        if (alphanumericKey(candPrefix) == prefixKey) {
          return true;
        }
      }
    }
  }

  return false;
}

QVector<HighlightSpan> findHighlightSpans(const QString &text, const QStringList &terms) {
  QVector<HighlightTerm> highlightTerms;
  highlightTerms.reserve(terms.size());
  for (const QString &term : terms) {
    highlightTerms.append({term, false, {}});
  }
  return findHighlightSpans(text, highlightTerms);
}

QVector<HighlightSpan> findHighlightSpans(const QString &text,
                                          const QVector<HighlightTerm> &terms) {
  if (text.isEmpty() || terms.isEmpty()) {
    return {};
  }
  QVector<HighlightSpan> rawSpans;
  for (const HighlightTerm &term : terms) {
    if (term.usesRegex()) {
      auto matches = term.regex.globalMatch(text);
      while (matches.hasNext()) {
        const QRegularExpressionMatch match = matches.next();
        if (match.capturedLength() > 0) {
          rawSpans.append({static_cast<int>(match.capturedStart()),
                           static_cast<int>(match.capturedLength())});
        }
      }
      continue;
    }

    const QString value = term.text.trimmed();
    if (value.isEmpty()) {
      continue;
    }
    const auto sensitivity = term.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    int pos = 0;
    while ((pos = text.indexOf(value, pos, sensitivity)) != -1) {
      rawSpans.append({pos, static_cast<int>(value.size())});
      pos += 1;
    }
  }
  if (rawSpans.isEmpty()) {
    return {};
  }
  std::sort(rawSpans.begin(), rawSpans.end(), [](const HighlightSpan &a, const HighlightSpan &b) {
    if (a.start != b.start) {
      return a.start < b.start;
    }
    return a.length > b.length;
  });

  QVector<HighlightSpan> merged;
  merged.reserve(rawSpans.size());
  for (const auto &span : rawSpans) {
    if (merged.isEmpty()) {
      merged.append(span);
      continue;
    }
    HighlightSpan &last = merged.last();
    const int lastEnd = last.start + last.length;
    const int spanEnd = span.start + span.length;
    if (span.start <= lastEnd) {
      if (spanEnd > lastEnd) {
        last.length = spanEnd - last.start;
      }
    } else {
      merged.append(span);
    }
  }
  return merged;
}

void drawHighlightedText(
    QPainter *painter, const QRect &rect, int alignment,
    const QString &text, const QStringList &terms,
    const QColor &defaultTextColor,
    const QColor &highlightBg,
    const QColor &highlightTextColor) {
  QVector<HighlightTerm> highlightTerms;
  highlightTerms.reserve(terms.size());
  for (const QString &term : terms) {
    highlightTerms.append({term, false, {}});
  }
  drawHighlightedText(painter, rect, alignment, text, highlightTerms, defaultTextColor,
                      highlightBg, highlightTextColor);
}

void drawHighlightedText(
    QPainter *painter, const QRect &rect, int alignment,
    const QString &text, const QVector<HighlightTerm> &terms,
    const QColor &defaultTextColor,
    const QColor &highlightBg,
    const QColor &highlightTextColor) {
  if (!painter || text.isEmpty() || !rect.isValid()) {
    return;
  }
  const QVector<HighlightSpan> spans = findHighlightSpans(text, terms);
  if (spans.isEmpty()) {
    painter->setPen(defaultTextColor);
    painter->drawText(rect, alignment, text);
    return;
  }

  const QFontMetrics fm = painter->fontMetrics();
  const int textHeight = fm.ascent() + fm.descent();
  int yBaseline = rect.top() + fm.ascent();
  if (alignment & Qt::AlignVCenter) {
    yBaseline = rect.top() + (rect.height() - textHeight) / 2 + fm.ascent();
  } else if (alignment & Qt::AlignBottom) {
    yBaseline = rect.bottom() - fm.descent();
  }
  const int yTop = yBaseline - fm.ascent();
  const int boxHeight = textHeight;

  int startX = rect.left();
  const int totalWidth = fm.horizontalAdvance(text);
  if (alignment & Qt::AlignHCenter) {
    startX = rect.left() + (rect.width() - totalWidth) / 2;
  } else if (alignment & Qt::AlignRight) {
    startX = rect.right() + 1 - totalWidth;
  }

  painter->save();
  painter->setClipRect(rect, Qt::IntersectClip);

  int currentIndex = 0;
  int currentX = startX;
  for (const auto &span : spans) {
    if (span.start > currentIndex) {
      const QString normalPart = text.mid(currentIndex, span.start - currentIndex);
      painter->setPen(defaultTextColor);
      painter->drawText(QPoint(currentX, yBaseline), normalPart);
      currentX += fm.horizontalAdvance(normalPart);
    }
    const QString matchPart = text.mid(span.start, span.length);
    const int matchWidth = fm.horizontalAdvance(matchPart);
    if (matchWidth > 0) {
      painter->fillRect(QRect(currentX, yTop, matchWidth, boxHeight), highlightBg);
      painter->setPen(highlightTextColor);
      painter->drawText(QPoint(currentX, yBaseline), matchPart);
      currentX += matchWidth;
    }
    currentIndex = span.start + span.length;
  }
  if (currentIndex < text.size()) {
    const QString tailPart = text.mid(currentIndex);
    painter->setPen(defaultTextColor);
    painter->drawText(QPoint(currentX, yBaseline), tailPart);
  }
  painter->restore();
}

} }
