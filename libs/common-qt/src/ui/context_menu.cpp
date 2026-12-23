#include "common-qt/context_menu.h"
#include "common-qt/persistent_menu.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QPoint>

#include "common-qt/browser_launcher.h"
#include "common-qt/clipboard.h"
#include "common-qt/shell_actions.h"

namespace CommonUi::ContextMenu {

namespace {

QIcon themedIcon(const QString &name) {
  return QIcon::fromTheme(name);
}

void styleContextMenu(QMenu *menu) {
  setCompact(menu);
  setTextStyle(menu, {ColorRole::PrimaryText, FontScale::Xs});
}

}
QAction *addRevealInFileManager(QMenu *menu, const QString &path) {
  if (!menu || path.isEmpty()) {
    return nullptr;
  }
  QAction *action = menu->addAction(themedIcon(QStringLiteral("system-file-manager")),
                                    QStringLiteral("Reveal in File Manager"));
  action->setShortcut(QKeySequence(Qt::Key_Space));
  QObject::connect(action, &QAction::triggered, menu,
                   [path]() { ShellActions::revealInFileManager(path); });
  return action;
}

QAction *addCopyPath(QMenu *menu, const QString &path) {
  if (!menu || path.isEmpty()) {
    return nullptr;
  }
  QAction *action =
      menu->addAction(themedIcon(QStringLiteral("edit-copy")), QStringLiteral("Copy Full Path"));
  action->setShortcut(QKeySequence(QStringLiteral("Ctrl+Alt+C")));
  QObject::connect(action, &QAction::triggered, menu,
                   [path]() { Clipboard::copyText(path); });
  return action;
}

QAction *addCopyUrl(QMenu *menu, const QString &url) {
  if (!menu || url.isEmpty()) {
    return nullptr;
  }
  QAction *action =
      menu->addAction(themedIcon(QStringLiteral("edit-copy")), QStringLiteral("Copy URL"));
  QObject::connect(action, &QAction::triggered, menu,
                   [url]() { Clipboard::copyText(url); });
  return action;
}

QAction *addOpenInBrowser(QMenu *menu, const QString &url,
                          const QString &preferredBrowser) {
  if (!menu || url.isEmpty()) {
    return nullptr;
  }
  QAction *action = menu->addAction(themedIcon(QStringLiteral("internet-web-browser")),
                                    QStringLiteral("Open in Browser"));
  QObject::connect(action, &QAction::triggered, menu, [url, preferredBrowser]() {
    openUrlInBrowser(url, preferredBrowser);
  });
  return action;
}

StandardFileActions populateStandardFileActions(QMenu *menu,
                                                const QString &filePath,
                                                const QString &url) {
  StandardFileActions actions;
  if (!menu) {
    return actions;
  }
  actions.reveal = addRevealInFileManager(menu, filePath);
  actions.copyPath = addCopyPath(menu, filePath);
  actions.openInBrowser = addOpenInBrowser(menu, url);
  return actions;
}

ContextMenuBuilder::ContextMenuBuilder(QWidget *parent) : m_parent(parent) {}

ContextMenuBuilder::~ContextMenuBuilder() {
  // The builder owns the menu until takeMenu() transfers it. Parenting the
  // menu to the window keeps it alive while exec() runs, but should not extend
  // its lifetime past this scope (otherwise every context-menu invocation
  // leaves another hidden QMenu attached to the window).
  delete m_menu;
}

QMenu *ContextMenuBuilder::ensureMenu() {
  if (!m_menu) {
    m_menu = new QMenu(m_parent);
    styleContextMenu(m_menu);
  }
  return m_menu;
}

QAction *ContextMenuBuilder::addAction(const QString &text, std::function<void()> handler,
                                       const QKeySequence &shortcut, bool enabled) {
  QAction *action = ensureMenu()->addAction(text);
  action->setEnabled(enabled);
  if (!shortcut.isEmpty()) {
    action->setShortcut(shortcut);
  }
  if (handler) {
    QObject::connect(action, &QAction::triggered, m_menu,
                     [handler = std::move(handler)](bool) { handler(); });
  }
  return action;
}

QAction *ContextMenuBuilder::addAction(const QIcon &icon, const QString &text,
                                       std::function<void()> handler, const QKeySequence &shortcut,
                                       bool enabled) {
  QAction *action = addAction(text, std::move(handler), shortcut, enabled);
  action->setIcon(icon);
  return action;
}

QAction *ContextMenuBuilder::addCheckableAction(const QString &text, bool checked,
                                                std::function<void()> handler,
                                                const QKeySequence &shortcut, bool enabled) {
  QAction *action = addAction(text, std::move(handler), shortcut, enabled);
  action->setCheckable(true);
  action->setChecked(checked);
  return action;
}

QAction *ContextMenuBuilder::addCopyText(const QString &text, const QString &label) {
  if (text.isEmpty()) {
    return nullptr;
  }
  return addAction(themedIcon(QStringLiteral("edit-copy")), label,
                   [text]() { Clipboard::copyText(text); });
}

QAction *ContextMenuBuilder::addCopyPath(const QString &path, const QString &label) {
  if (path.isEmpty()) {
    return nullptr;
  }
  return addAction(
      themedIcon(QStringLiteral("edit-copy")), label, [path]() { Clipboard::copyText(path); },
      QKeySequence(QStringLiteral("Ctrl+Alt+C")));
}

QAction *ContextMenuBuilder::addCopyUrl(const QString &url, const QString &label) {
  return addCopyText(url, label);
}

QAction *ContextMenuBuilder::addOpenInBrowser(const QString &url, const QString &label,
                                              const QString &preferredBrowser) {
  if (url.isEmpty()) {
    return nullptr;
  }
  return addAction(themedIcon(QStringLiteral("internet-web-browser")), label,
                   [url, preferredBrowser]() { openUrlInBrowser(url, preferredBrowser); });
}

QAction *ContextMenuBuilder::addRevealInFileManager(const QString &path, const QString &label) {
  if (path.isEmpty()) {
    return nullptr;
  }
  return addAction(
      themedIcon(QStringLiteral("system-file-manager")), label,
      [path]() { ShellActions::revealInFileManager(path); }, QKeySequence(Qt::Key_Space));
}

QMenu *ContextMenuBuilder::addMenu(const QString &title) {
  // Submenus are persistent by default: checkable entries toggle in place while
  // ordinary entries still close the menu. This makes the generated
  // checkbox-list pattern work in every app without opting in.
  QMenu *parentMenu = ensureMenu();
  auto *submenu = new PersistentMenu(title, parentMenu);
  styleContextMenu(submenu);
  parentMenu->addMenu(submenu);
  return submenu;
}

QMenu *ContextMenuBuilder::addMenu(const QIcon &icon, const QString &title) {
  QMenu *submenu = addMenu(title);
  submenu->setIcon(icon);
  return submenu;
}

CommonUi::PersistentMenu *ContextMenuBuilder::addPersistentMenu(const QString &title) {
  return static_cast<CommonUi::PersistentMenu *>(addMenu(title));
}

CommonUi::PersistentMenu *ContextMenuBuilder::addPersistentMenu(const QIcon &icon,
                                                                const QString &title) {
  CommonUi::PersistentMenu *menu = addPersistentMenu(title);
  menu->setIcon(icon);
  return menu;
}

ContextMenuBuilder &ContextMenuBuilder::addSeparator() {
  ensureMenu()->addSeparator();
  return *this;
}

bool ContextMenuBuilder::isEmpty() const {
  return !m_menu || m_menu->actions().isEmpty();
}

QMenu *ContextMenuBuilder::menu() const {
  return m_menu;
}

QMenu *ContextMenuBuilder::takeMenu() {
  QMenu *menu = ensureMenu();
  m_menu = nullptr;
  return menu;
}

QAction *ContextMenuBuilder::exec(const QPoint &globalPos) {
  return ensureMenu()->exec(globalPos);
}

}
