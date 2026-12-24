#pragma once

#include <common-qt/overlay_panel.h>
#include <common-qt/thumbnail_manager.h>
#include <QHash>
#include <QPointer>
#include <QWidget>

class QLabel;
class QTreeView;
class MediaTreeWidget;

/// Minimal file-navigator overlay for the Watchlist tab: dimmed window, one
/// panel holding the shared media tree. Clicking the dimmed area or pressing
/// Escape closes it, so it behaves like a modal without blocking the app.
class MediaTreePopup : public CommonUi::OverlayPanel {
  Q_OBJECT
public:
  MediaTreePopup(CommonUi::ThumbnailManager *thumbMgr, QWidget *parentWindow);

  /// Shows the tree over `rootFolders` with `targetPath` selected. When the
  /// target file no longer exists the tree focuses its folder instead.
  void showAtPath(const QList<QString> &rootFolders, const QString &targetPath,
                  const QString &lastPlayedPath = QString());

  /// Labels the direct children of the shown marked folders (full path ->
  /// name), so a release folder reads as the show it holds.
  void setChildDisplayNames(const QHash<QString, QString> &namesByPath);
  QStringList topLevelChildPaths() const;

  MediaTreeWidget *treeWidget() const { return m_tree; }

signals:
  void fileActivated(const QString &path);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QLabel *m_pathLabel = nullptr;
  MediaTreeWidget *m_tree = nullptr;
  /// The filtered view, kept separately: the popup is destroyed after its
  /// panel's children, so `m_tree` can already be gone when the view delivers
  /// its last events.
  QPointer<QTreeView> m_treeView;
};
