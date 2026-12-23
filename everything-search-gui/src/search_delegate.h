#pragma once

#include "es_core.h"
#include <QPoint>
#include <QStyledItemDelegate>

#include <optional>

// Delegate painting search result rows.

namespace CommonUi {
class SearchHighlighter;
}

class SearchDelegate : public QStyledItemDelegate {
    Q_OBJECT
public:
    /// Size the icon column is laid out for; keep the column width in step.
    static constexpr int IconSize = 16;

    explicit SearchDelegate(QObject *parent = nullptr);

    /// Paints the query's terms in the visible name and directory cells.
    void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter) {
        m_highlighter = highlighter;
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

protected:
    /// The pointer in global coordinates; nullopt when the platform reports no
    /// cursor (offscreen). Tests override it to drive the hover band.
    virtual std::optional<QPoint> pointerGlobalPosition() const;

private:
    /// True when `index`'s row is under the pointer right now. The view's
    /// State_MouseOver outlives a click and a leave it never sees, so a band
    /// derived from it sticks to a row the pointer left; the cursor is the
    /// only truthful source.
    bool pointerOverRow(const QStyleOptionViewItem &option, const QModelIndex &index) const;

    const CommonUi::SearchHighlighter *m_highlighter = nullptr;
};
