#include <common-qt/shortcut_map.h>

#include <common-qt/shortcut_help_dialog.h>

#include <common-qt/widgets.h>

namespace CommonUi {

ShortcutMap::ShortcutMap(QWidget *parent) : QObject(parent), m_parent(parent) {}

QString ShortcutMap::keyId(const QKeySequence &key) const {
  return key.toString(QKeySequence::PortableText);
}

void ShortcutMap::add(const QKeySequence &key, std::function<void()> fn,
                      const QString &description) {
  remove(key);
  auto *shortcut = new QShortcut(key, m_parent);
  shortcut->setContext(Qt::WindowShortcut);
  connect(shortcut, &QShortcut::activated, this, [fn = std::move(fn)]() {
    if (fn) {
      fn();
    }
  });
  m_shortcuts.append(shortcut);
  if (!description.isEmpty()) {
    m_descriptions.append({key, description});
  }
}

void ShortcutMap::add(const QKeySequence &key, QAbstractButton *toggleTarget,
                      const QString &description) {
  if (!toggleTarget) {
    return;
  }
  add(key, [toggleTarget]() { toggleTarget->click(); }, description);
}

bool ShortcutMap::contains(const QKeySequence &key) const {
  const QString id = keyId(key);
  return std::any_of(m_shortcuts.cbegin(), m_shortcuts.cend(),
                     [&id](const QShortcut *shortcut) {
                       return shortcut && shortcut->key().toString(QKeySequence::PortableText) == id;
                     });
}

void ShortcutMap::remove(const QKeySequence &key) {
  const QString id = keyId(key);
  for (int i = m_shortcuts.size() - 1; i >= 0; --i) {
    QShortcut *shortcut = m_shortcuts.at(i);
    if (shortcut && shortcut->key().toString(QKeySequence::PortableText) == id) {
      m_shortcuts.removeAt(i);
      delete shortcut;
    }
  }
  m_descriptions.erase(
      std::remove_if(m_descriptions.begin(), m_descriptions.end(),
                     [&key](const auto &entry) { return entry.first == key; }),
      m_descriptions.end());
}

void ShortcutMap::clear() {
  for (QShortcut *shortcut : m_shortcuts) {
    delete shortcut;
  }
  m_shortcuts.clear();
  m_descriptions.clear();
}

QString ShortcutMap::keyLabel(const QKeySequence &key) {
  return key.toString(QKeySequence::NativeText);
}

ShortcutHelpDialog *ShortcutMap::showHelpDialog(QWidget *parent, const QString &title) {
  auto *dialog = new ShortcutHelpDialog(m_descriptions, parent ? parent : m_parent, title);
  dialog->show();
  return dialog;
}

QString ShortcutMap::helpText() const {
  QString text;
  for (const auto &entry : m_descriptions) {
    if (!text.isEmpty()) {
      text.append('\n');
    }
    text.append(entry.first.toString(QKeySequence::NativeText));
    text.append(QStringLiteral(" — "));
    text.append(entry.second);
  }
  return text;
}

}