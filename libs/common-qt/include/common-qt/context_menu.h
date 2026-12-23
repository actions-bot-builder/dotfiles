#pragma once

#include <QKeySequence>
#include <QPointer>
#include <QString>

#include <functional>

class QAction;
class QIcon;
class QMenu;
class QPoint;
class QWidget;

namespace CommonUi {
class PersistentMenu;
}

namespace CommonUi::ContextMenu {

/// Adds a pre-wired standard action to `menu`; pointer only for comparison with exec().
QAction *addRevealInFileManager(QMenu *menu, const QString &path);
QAction *addCopyPath(QMenu *menu, const QString &path);
QAction *addCopyUrl(QMenu *menu, const QString &url);
QAction *addOpenInBrowser(QMenu *menu, const QString &url,
                          const QString &preferredBrowser = QString());

struct StandardFileActions {
  QAction *reveal = nullptr;
  QAction *copyPath = nullptr;
  QAction *openInBrowser = nullptr;
};

/// Adds all applicable standard actions for `filePath`/`url` (empty skips that group).
StandardFileActions populateStandardFileActions(
    QMenu *menu, const QString &filePath, const QString &url = QString());

/// Fluent context menu builder: each call adds an action with connected handler.
/// Builder only describes the menu; exec() runs it modally; takeMenu() transfers ownership.
class ContextMenuBuilder {
public:
  explicit ContextMenuBuilder(QWidget *parent = nullptr);
  ~ContextMenuBuilder();

  ContextMenuBuilder(const ContextMenuBuilder &) = delete;
  ContextMenuBuilder &operator=(const ContextMenuBuilder &) = delete;

  /// Adds action with handler; `shortcut` shown next to label (no global binding).
  QAction *addAction(const QString &text, std::function<void()> handler,
                     const QKeySequence &shortcut = QKeySequence(), bool enabled = true);
  QAction *addAction(const QIcon &icon, const QString &text, std::function<void()> handler,
                     const QKeySequence &shortcut = QKeySequence(), bool enabled = true);

  /// Checkable entry; handler runs after toggle.
  QAction *addCheckableAction(const QString &text, bool checked, std::function<void()> handler,
                              const QKeySequence &shortcut = QKeySequence(), bool enabled = true);

  /// Standard actions with default labels/icons/shortcuts. Empty payload adds nothing.
  QAction *addCopyText(const QString &text, const QString &label = QStringLiteral("Copy"));
  QAction *addCopyPath(const QString &path,
                       const QString &label = QStringLiteral("Copy Full Path"));
  QAction *addCopyUrl(const QString &url, const QString &label = QStringLiteral("Copy URL"));
  QAction *addOpenInBrowser(const QString &url,
                            const QString &label = QStringLiteral("Open in Browser"),
                            const QString &preferredBrowser = QString());
  QAction *addRevealInFileManager(const QString &path,
                                  const QString &label = QStringLiteral("Reveal in File Manager"));

  /// Adds a submenu owned by the builder's menu. The submenu is persistent:
  /// its checkable entries toggle in place instead of closing the menu.
  QMenu *addMenu(const QString &title);
  QMenu *addMenu(const QIcon &icon, const QString &title);

  /// Same submenu, typed as PersistentMenu for callers that add checkable
  /// entries through its helper.
  CommonUi::PersistentMenu *addPersistentMenu(const QString &title);
  CommonUi::PersistentMenu *addPersistentMenu(const QIcon &icon, const QString &title);

  ContextMenuBuilder &addSeparator();

  bool isEmpty() const;
  QMenu *menu() const;

  /// Releases the menu from the builder. Its QWidget parent, if any, stays the same.
  QMenu *takeMenu();

  /// Runs menu at `globalPos`; handlers fire before return.
  QAction *exec(const QPoint &globalPos);

private:
  QMenu *ensureMenu();

  QPointer<QWidget> m_parent;
  QPointer<QMenu> m_menu;
};

}