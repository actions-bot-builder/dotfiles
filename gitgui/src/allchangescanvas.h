#pragma once

#include "gitquery.h"

#include <QHash>
#include <QVector>
#include <QWidget>

#include <functional>
#include <utility>

class QHideEvent;
class QResizeEvent;
class QScrollArea;
class QShowEvent;

struct ImageDiffLoadResult;

struct AllChangesRow {
  enum class Kind { Repository, File, Error, Empty };

  Kind kind = Kind::Empty;
  QString repositoryRoot;
  QString repositoryName;
  QString message;
  GitItem item;
  QString identity;
  WorkingTreeDiffScope scope = WorkingTreeDiffScope::Combined;
};

struct AllChangesDiffRequest {
  QString repositoryRoot;
  GitItem item;
  QString identity;
  WorkingTreeDiffScope scope = WorkingTreeDiffScope::Combined;
};

/// A virtual scroll canvas for the aggregate working-tree diff list.
class AllChangesCanvas final : public QWidget {
public:
  using DiffLookup = std::function<bool(const QString &, QString *, QString *)>;
  using ImageDiffLookup = std::function<bool(const QString &, ImageDiffLoadResult *)>;
  using DiffDemand = std::function<void(const QVector<AllChangesDiffRequest> &)>;
  using EditHandler = std::function<void(const AllChangesRow &)>;

  AllChangesCanvas(QScrollArea *scroll, DiffLookup lookup, DiffDemand demand,
                   ImageDiffLookup imageLookup = {});

  void setRows(QVector<AllChangesRow> rows);
  void diffReady(const QString &identity);
  void setEditHandler(EditHandler handler) { m_editHandler = std::move(handler); }
  void disableDiffDemand() { m_diffDemand = {}; }

protected:
  void resizeEvent(QResizeEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

private:
  int estimatedHeight(const AllChangesRow &row) const;
  int rowIndexAt(int y) const;
  void rebuildRowPositions();
  void clearMaterializedRows();
  QWidget *createRow(int index);
  int measuredHeight(int index, QWidget *row) const;
  void refreshVisibleRows();
  void refreshVisibleRowsOnce();

  QScrollArea *m_scroll = nullptr;
  DiffLookup m_diffLookup;
  ImageDiffLookup m_imageDiffLookup;
  DiffDemand m_diffDemand;
  EditHandler m_editHandler;
  QVector<AllChangesRow> m_rows;
  QVector<int> m_rowHeights;
  QVector<int> m_rowTops;
  QHash<int, QWidget *> m_materialized;
  int m_totalHeight = 0;
  bool m_refreshingRows = false;
  bool m_refreshAgain = false;
};
