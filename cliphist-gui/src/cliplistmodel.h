#pragma once

#include "clip_thumbnail_provider.h"
#include "clipentry.h"
#include <common-qt/entity_list_model.h>
#include <common-qt/search_highlighter.h>
#include <QList>
#include <QRegularExpression>
#include <QSet>
#include <optional>

// Clipboard history list model with search filters.

class ClipListModel : public CommonUi::EntityListModel<ClipEntry> {
    Q_OBJECT
public:
    enum Roles {
        IsBinaryRole = Qt::UserRole + 1,
        IsColorRole,
        ColorRole,
        IsPinnedRole,
        SearchTextRole,
        IsSongUrlRole,
        SongUrlRole
    };

    /// `decoder` is optional: a model without one simply never paints a
    /// thumbnail (the filter/sort suites construct it that way).
    explicit ClipListModel(IClipDecoder *decoder = nullptr, QObject *parent = nullptr);

    void clearEntries();
    void appendEntries(const QList<ClipEntry> &entries);
    void setEntries(QList<ClipEntry> entries);
    void setFilter(const QString &query);
    QString filterQuery() const { return m_currentQuery; }
    void setCaseSensitive(bool caseSensitive);
    bool isCaseSensitive() const { return m_caseSensitive; }
    void setRegexEnabled(bool enabled);
    bool isRegexEnabled() const { return m_regexEnabled; }
    void updateEntryFullText(const QString &entryId, const QString &text);

    /// The terms the active query paints, reflecting the case and regex modes
    /// used for filtering. Negated terms are not painted.
    CommonUi::SearchHighlightSet highlightSet() const;

    bool removeEntry(const QString &entryId);
    bool removeEntryAt(int row);

    void setPinnedOnly(bool pinnedOnly);
    bool pinnedOnly() const { return m_pinnedOnly; }

    void setPinnedIds(const QSet<QString> &pinnedIds);
    QSet<QString> pinnedIds() const { return m_pinnedIds; }
    void setEntryPinned(const QString &entryId, bool pinned);
    bool isEntryPinned(const QString &entryId) const;
    void setPinnedEntries(const QList<ClipEntry> &pinnedEntries);

signals:
    /// The filter was re-parsed, so the delegate's painted terms changed.
    void highlightTermsChanged();

public:
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

    std::optional<ClipEntry> entryAt(int row) const;
    /// The active list, not always m_entries: "Pinned only" shows m_pinnedEntries.
    int totalCount() const override { return activeEntries().size(); }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    struct SearchTerm {
        QString text;
        QString textLower;
        QRegularExpression regex;
        bool regexValid = false;
        bool negated = false;
        bool quoted = false;
    };
    struct ParsedFilter {
        QList<SearchTerm> terms;
        bool requireText = false;
        bool requireImage = false;
        bool requireSong = false;
        bool hasInvalidType = false;
    };

    void rebuildFilter();
    void invalidateFilterRows();
    bool matchesEntry(const ClipEntry &entry, const SearchTerm &term) const;
    QStandardItem *makeStorageRow(const ClipEntry &entry) const;
    const QList<ClipEntry> &activeEntries() const;
    QList<ClipEntry> &activeEntries();
    void rebuildStorage();

    IClipDecoder *m_decoder;
    QList<ClipEntry> m_pinnedEntries;
    QString m_currentQuery;
    bool m_caseSensitive = false;
    bool m_regexEnabled = false;
    ParsedFilter m_parsedFilter;
    bool m_pinnedOnly = false;
    QSet<QString> m_pinnedIds;
};
