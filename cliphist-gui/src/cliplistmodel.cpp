#include "cliplistmodel.h"
#include <common-qt/prelude.h>

#include <common-qt/color_utils.h>
#include <common-qt/design_tokens.h>


namespace {
bool isValidColorEntry(const QString &text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || trimmed.size() > 64) {
    return false;
  }
  static const QRegularExpression issueRefRegex(
      R"((?i)\b(?:pr|issue|bug|ticket|task|commit|patch)\s*#\d|\w+#\d)",
      QRegularExpression::CaseInsensitiveOption);
  if (issueRefRegex.match(trimmed).hasMatch()) {
    return false;
  }
  static const QRegularExpression attachedHashRegex(R"(\w#)");
  if (attachedHashRegex.match(trimmed).hasMatch()) {
    return false;
  }
  return true;
}

struct RawSearchToken {
  QString value;
  bool quoted = false;
  bool hasNotPrefix = false;
  bool hasTypePrefix = false;
};

QList<RawSearchToken> tokenizeSearchQuery(const QString &query) {
  QList<RawSearchToken> tokens;
  const int len = query.size();
  int i = 0;

  while (i < len) {
    while (i < len && query.at(i).isSpace()) {
      ++i;
    }
    if (i >= len) {
      break;
    }

    RawSearchToken token;
    if (query.mid(i, 4).compare(QLatin1String("not:"), Qt::CaseInsensitive) == 0) {
      token.hasNotPrefix = true;
      i += 4;
    } else if (query.mid(i, 5).compare(QLatin1String("type:"), Qt::CaseInsensitive) == 0) {
      token.hasTypePrefix = true;
      i += 5;
    }

    bool inQuotes = false;
    while (i < len) {
      const QChar ch = query.at(i);
      if (!inQuotes && ch.isSpace()) {
        break;
      }
      if (ch == QLatin1Char('\\') && i + 1 < len && query.at(i + 1) == QLatin1Char('"')) {
        token.value.append(QLatin1Char('"'));
        i += 2;
        continue;
      }
      if (ch == QLatin1Char('"')) {
        inQuotes = !inQuotes;
        token.quoted = true;
        ++i;
        continue;
      }
      token.value.append(ch);
      ++i;
    }

    tokens.append(std::move(token));
  }
  return tokens;
}
} // namespace

ClipListModel::ClipListModel(IClipDecoder *decoder, QObject *parent)
    : CommonUi::EntityListModel<ClipEntry>(parent), m_decoder(decoder) {
  setRowBuilder([this](const ClipEntry &entry) { return makeStorageRow(entry); });
  setSearchRoles({SearchTextRole});
}

void ClipListModel::clearEntries() {
  m_entries.clear();
  rebuildStorage();
}

void ClipListModel::appendEntries(const QList<ClipEntry> &entries) {
  for (ClipEntry entry : entries) {
    if (m_pinnedIds.contains(entry.entryId)) entry.isPinned = true;
    if (std::any_of(m_entries.cbegin(), m_entries.cend(),
                    [&entry](const ClipEntry &old) {
                      return old.entryId == entry.entryId;
                    })) {
      continue;
    }
    if (!entry.isBinary && !entry.isSongUrl) {
      if (const auto songUrl = parseSongUrl(entry.displayText)) {
        entry.isSongUrl = true;
        entry.songUrl = *songUrl;
      }
    }
    if (!entry.isBinary && !entry.isColor && !entry.isSongUrl) {
      if (const auto color = CommonUi::ColorUtils::parseHexColor(entry.displayText)) {
        if (isValidColorEntry(entry.displayText)) {
          entry.isColor = true;
          entry.color = *color;
        }
      }
    }
    m_entries.append(std::move(entry));
    if (!m_pinnedOnly) {
      m_storage.appendRow(makeStorageRow(m_entries.constLast()));
    }
  }
}

void ClipListModel::setEntries(QList<ClipEntry> entries) {
  m_entries.clear();
  m_storage.clear();
  appendEntries(entries);
  if (m_pinnedOnly) rebuildStorage();
}

void ClipListModel::updateEntryFullText(const QString &entryId,
                                        const QString &text) {
  const QString lowered = text.toCaseFolded();
  for (int i = 0; i < m_entries.size(); ++i) {
    if (m_entries[i].entryId == entryId) {
      m_entries[i].fullText = text;
      m_entries[i].fullTextLower = lowered;
      if (!m_pinnedOnly) {
        if (QStandardItem *row = m_storage.item(i)) {
          row->setData(m_entries[i].displayTextLower + QLatin1Char(' ') + lowered,
                       SearchTextRole);
        }
      }
      break;
    }
  }
  for (int i = 0; i < m_pinnedEntries.size(); ++i) {
    if (m_pinnedEntries[i].entryId == entryId) {
      m_pinnedEntries[i].fullText = text;
      m_pinnedEntries[i].fullTextLower = lowered;
      if (m_pinnedOnly) {
        if (QStandardItem *row = m_storage.item(i)) {
          row->setData(m_pinnedEntries[i].displayTextLower + QLatin1Char(' ') + lowered,
                       SearchTextRole);
        }
      }
      break;
    }
  }
}

bool ClipListModel::removeEntry(const QString &entryId) {
  const auto removeById = [&entryId](QList<ClipEntry> &entries) {
    for (int row = 0; row < entries.size(); ++row) {
      if (entries[row].entryId == entryId) {
        entries.removeAt(row);
        return row;
      }
    }
    return -1;
  };

  bool removed = false;
  int storageRow = -1;

  if (m_pinnedOnly) {
    storageRow = removeById(m_pinnedEntries);
    if (storageRow >= 0) removed = true;
    if (removeById(m_entries) >= 0) removed = true;
  } else {
    storageRow = removeById(m_entries);
    if (storageRow >= 0) removed = true;
    if (removeById(m_pinnedEntries) >= 0) removed = true;
  }

  m_pinnedIds.remove(entryId);
  if (storageRow >= 0) m_storage.removeRow(storageRow);
  return removed;
}

bool ClipListModel::removeEntryAt(int row) {
  const std::optional<ClipEntry> entry = entryAt(row);
  return entry && removeEntry(entry->entryId);
}

void ClipListModel::setPinnedOnly(bool pinnedOnly) {
  if (m_pinnedOnly == pinnedOnly) return;
  m_pinnedOnly = pinnedOnly;
  rebuildStorage();
}

void ClipListModel::setPinnedIds(const QSet<QString> &pinnedIds) {
  m_pinnedIds = pinnedIds;
  for (ClipEntry &entry : m_entries)
    entry.isPinned = m_pinnedIds.contains(entry.entryId);
  for (ClipEntry &entry : m_pinnedEntries)
    entry.isPinned = m_pinnedIds.contains(entry.entryId);
  if (m_pinnedOnly) {
    rebuildStorage();
  } else {
    for (int i = 0; i < m_entries.size(); ++i) {
      if (QStandardItem *row = m_storage.item(i)) {
        row->setData(m_entries[i].isPinned, IsPinnedRole);
      }
    }
  }
}

void ClipListModel::setEntryPinned(const QString &entryId, bool pinned) {
  if (pinned) m_pinnedIds.insert(entryId);
  else m_pinnedIds.remove(entryId);

  for (ClipEntry &entry : m_entries) {
    if (entry.entryId == entryId) entry.isPinned = pinned;
  }
  for (int i = 0; i < m_pinnedEntries.size(); ++i) {
    if (m_pinnedEntries[i].entryId == entryId) {
      if (!pinned) m_pinnedEntries.removeAt(i);
      else m_pinnedEntries[i].isPinned = true;
      if (m_pinnedOnly) rebuildStorage();
      else {
        const auto source = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                         [&entryId](const ClipEntry &entry) {
                                           return entry.entryId == entryId;
                                         });
        if (source != m_entries.cend()) {
          const int row = static_cast<int>(source - m_entries.cbegin());
          if (QStandardItem *storageRow = m_storage.item(row)) {
            storageRow->setData(pinned, IsPinnedRole);
          }
        }
      }
      return;
    }
  }
  if (pinned) {
    const auto found = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                    [&entryId](const ClipEntry &entry) {
                                      return entry.entryId == entryId;
                                    });
    if (found != m_entries.cend()) m_pinnedEntries.prepend(*found);
  }
  if (m_pinnedOnly) rebuildStorage();
  else {
    const auto source = std::find_if(m_entries.cbegin(), m_entries.cend(),
                                     [&entryId](const ClipEntry &entry) {
                                       return entry.entryId == entryId;
                                     });
    if (source != m_entries.cend()) {
      const int row = static_cast<int>(source - m_entries.cbegin());
      if (QStandardItem *storageRow = m_storage.item(row)) {
        storageRow->setData(pinned, IsPinnedRole);
      }
    }
  }
}

bool ClipListModel::isEntryPinned(const QString &entryId) const {
  return m_pinnedIds.contains(entryId);
}

void ClipListModel::setPinnedEntries(const QList<ClipEntry> &pinnedEntries) {
  m_pinnedEntries = pinnedEntries;
  for (ClipEntry &entry : m_pinnedEntries) {
    m_pinnedIds.insert(entry.entryId);
    entry.isPinned = true;
    if (!entry.isBinary && !entry.isSongUrl) {
      if (const auto songUrl = parseSongUrl(entry.displayText)) {
        entry.isSongUrl = true;
        entry.songUrl = *songUrl;
      }
    }
    if (!entry.isBinary && !entry.isColor && !entry.isSongUrl) {
      if (const auto color = CommonUi::ColorUtils::parseHexColor(entry.displayText)) {
        if (isValidColorEntry(entry.displayText)) {
          entry.isColor = true;
          entry.color = *color;
        }
      }
    }
  }
  for (ClipEntry &entry : m_entries) {
    entry.isPinned = m_pinnedIds.contains(entry.entryId);
  }
  rebuildStorage();
}

const QList<ClipEntry> &ClipListModel::activeEntries() const {
  return m_pinnedOnly ? m_pinnedEntries : m_entries;
}

QList<ClipEntry> &ClipListModel::activeEntries() {
  return m_pinnedOnly ? m_pinnedEntries : m_entries;
}

void ClipListModel::rebuildStorage() {
  m_storage.clear();
  for (const ClipEntry &entry : activeEntries()) {
    m_storage.appendRow(makeStorageRow(entry));
  }
}

QStandardItem *ClipListModel::makeStorageRow(const ClipEntry &entry) const {
  QString display = entry.displayText;
  if (!entry.isBinary) {
    display = display.section('\n', 0, 0);
    if (display.endsWith('\r')) display.chop(1);
    display.replace('\t', ' ');
    if (display.size() > 200) display = display.left(200) + QChar(0x2026);
  }
  auto *row = new QStandardItem(display);
  row->setData(entry.isBinary, IsBinaryRole);
  row->setData(entry.isColor, IsColorRole);
  row->setData(entry.color, ColorRole);
  row->setData(entry.isPinned, IsPinnedRole);
  row->setData(entry.isSongUrl, IsSongUrlRole);
  row->setData(entry.songUrl, SongUrlRole);
  row->setData(entry.displayTextLower + QLatin1Char(' ') + entry.fullTextLower,
               SearchTextRole);
  return row;
}

std::optional<ClipEntry> ClipListModel::entryAt(int row) const {
  const QModelIndex source = mapToSource(index(row, 0));
  if (!source.isValid() || source.row() < 0 ||
      source.row() >= activeEntries().size()) {
    return std::nullopt;
  }
  return activeEntries().at(source.row());
}

QVariant ClipListModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid()) return {};
  if (role == Qt::DecorationRole) {
    const std::optional<ClipEntry> entry = entryAt(index.row());
    if (!entry) return {};
    if (entry->isBinary) {
      if (!m_decoder) return {};
      const QPixmap pixmap = m_decoder->thumbnail(entry->entryId);
      if (pixmap.isNull()) {
        m_decoder->requestDecode(*entry);
        return m_decoder->placeholderIcon();
      }
      return pixmap;
    }
    if (entry->isColor && entry->color.isValid())
      return CommonUi::ColorUtils::createColorSquare(
          entry->color, CommonUi::DesignTokens::List::SwatchSize);
    return {};
  }
  return CommonUi::EntityListModel<ClipEntry>::data(index, role);
}

void ClipListModel::setFilter(const QString &query) {
  m_currentQuery = query;
  rebuildFilter();
  invalidateFilterRows();
}

void ClipListModel::setCaseSensitive(bool caseSensitive) {
  if (m_caseSensitive == caseSensitive) return;
  m_caseSensitive = caseSensitive;
  rebuildFilter();
  invalidateFilterRows();
}

void ClipListModel::setRegexEnabled(bool enabled) {
  if (m_regexEnabled == enabled) return;
  m_regexEnabled = enabled;
  rebuildFilter();
  invalidateFilterRows();
}

void ClipListModel::invalidateFilterRows() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
}

void ClipListModel::rebuildFilter() {
  ParsedFilter parsed;
  const QList<RawSearchToken> tokens = tokenizeSearchQuery(m_currentQuery);
  const QRegularExpression::PatternOptions regexOpts =
      m_caseSensitive ? QRegularExpression::NoPatternOption
                      : QRegularExpression::CaseInsensitiveOption;

  for (const RawSearchToken &raw : tokens) {
    if (raw.hasTypePrefix) {
      const QString kind = raw.value.trimmed().toLower();
      if (kind.isEmpty()) {
        continue;
      }
      if (kind == QLatin1String("text")) {
        parsed.requireText = true;
      } else if (kind == QLatin1String("image")) {
        parsed.requireImage = true;
      } else if (kind == QLatin1String("song")) {
        parsed.requireSong = true;
      } else {
        parsed.hasInvalidType = true;
      }
      continue;
    }

    if (raw.value.isEmpty()) {
      continue;
    }

    SearchTerm term;
    term.text = raw.value;
    term.textLower = raw.value.toCaseFolded();
    term.negated = raw.hasNotPrefix;
    term.quoted = raw.quoted;
    if (m_regexEnabled) {
      term.regex = QRegularExpression(raw.value, regexOpts);
      term.regexValid = term.regex.isValid();
    }
    parsed.terms.append(std::move(term));
  }

  m_parsedFilter = std::move(parsed);
  emit highlightTermsChanged();
}

CommonUi::SearchHighlightSet ClipListModel::highlightSet() const {
  CommonUi::SearchHighlightSet set;
  for (const SearchTerm &term : m_parsedFilter.terms) {
    if (term.negated) {
      continue;
    }
    if (m_regexEnabled && !term.regexValid) {
      continue;
    }
    CommonUi::Text::HighlightTerm highlight;
    highlight.text = term.text;
    highlight.caseSensitive = m_caseSensitive;
    if (m_regexEnabled) {
      highlight.regex = term.regex;
    }
    set.terms.append(std::move(highlight));
  }
  return set;
}

bool ClipListModel::matchesEntry(const ClipEntry &entry, const SearchTerm &term) const {
  if (m_regexEnabled) {
    if (!term.regexValid) {
      return false;
    }
    if (term.regex.match(entry.displayText).hasMatch()) {
      return true;
    }
    return !entry.fullText.isEmpty() && term.regex.match(entry.fullText).hasMatch();
  }

  if (m_caseSensitive) {
    if (entry.displayText.contains(term.text, Qt::CaseSensitive)) {
      return true;
    }
    return !entry.fullText.isEmpty() && entry.fullText.contains(term.text, Qt::CaseSensitive);
  }

  if (entry.displayTextLower.contains(term.textLower)) {
    return true;
  }
  return !entry.fullTextLower.isEmpty() && entry.fullTextLower.contains(term.textLower);
}

bool ClipListModel::filterAcceptsRow(int sourceRow, const QModelIndex &) const {
  const auto &entries = activeEntries();
  if (sourceRow < 0 || sourceRow >= entries.size()) {
    return false;
  }
  const ClipEntry &entry = entries.at(sourceRow);

  if (m_parsedFilter.hasInvalidType) {
    return false;
  }
  if (m_parsedFilter.requireText && entry.isBinary) {
    return false;
  }
  if (m_parsedFilter.requireImage && !entry.isBinary) {
    return false;
  }
  if (m_parsedFilter.requireSong && !entry.isSongUrl) {
    return false;
  }

  for (const SearchTerm &term : m_parsedFilter.terms) {
    if (m_regexEnabled && !term.regexValid) {
      if (term.negated) {
        continue;
      }
      return false;
    }
    const bool matched = matchesEntry(entry, term);
    if (term.negated ? matched : !matched) {
      return false;
    }
  }
  return true;
}

