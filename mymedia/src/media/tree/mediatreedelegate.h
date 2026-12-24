#pragma once

#include <common-qt/search_highlighter.h>
#include <common-qt/thumbnail_manager.h>
#include <QStyledItemDelegate>

// Delegate for the local media directory tree.

using ThumbnailManager = CommonUi::ThumbnailManager;

class MediaTreeDelegate : public QStyledItemDelegate {
  Q_OBJECT
public:
  explicit MediaTreeDelegate(ThumbnailManager *thumbMgr, QObject *parent = nullptr);

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

  void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter) {
    m_highlighter = highlighter;
  }

private:
  ThumbnailManager *m_thumbMgr;
  const CommonUi::SearchHighlighter *m_highlighter = nullptr;
};
