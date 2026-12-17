/*
    KWin - the KDE window manager
    This file is part of the KDE project.

    SPDX-FileCopyrightText: 2007 Christian Nitschkowski
   <christian.nitschkowski@kdemail.net>

    SPDX-License-Identifier: GPL-3.0-or-later
*/
#include "thumbnailaside_config.h"

// Replaced internal "config-kwin.h" with KSharedConfig
#include <KSharedConfig>

// KConfigSkeleton
#include "thumbnailasideconfig.h"

// Dropped internal <kwineffects_interface.h> for native Qt DBus
#include <QDBusConnection>
#include <QDBusMessage>

#include <KActionCollection>
#include <KGlobalAccel>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KShortcutsEditor>
#include <QAction>
#include <QKeySequence>
#include <QVariant>

K_PLUGIN_CLASS(KWin::ThumbnailAsideEffectConfig)

namespace KWin {

ThumbnailAsideEffectConfig::ThumbnailAsideEffectConfig(
    QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data) {
  m_ui.setupUi(widget());

  connect(m_ui.editor, &KShortcutsEditor::keyChange, this,
          &KCModule::markAsChanged);

  ThumbnailAsideConfig::instance(
      KSharedConfig::openConfig(QStringLiteral("kwinrc")));
  addConfig(ThumbnailAsideConfig::self(), widget());

  // Shortcut config. The shortcut belongs to the component "kwin"!
  m_actionCollection = new KActionCollection(this, QStringLiteral("kwin"));

  m_actionCollection->setComponentDisplayName(i18n("KWin"));
  m_actionCollection->setConfigGroup(QStringLiteral("ThumbnailAside"));
  m_actionCollection->setConfigGlobal(true);

  QAction *a =
      m_actionCollection->addAction(QStringLiteral("ToggleCurrentThumbnail"));
  a->setText(i18n("Toggle Pin for Current Window"));
  a->setProperty("isConfigurationAction", true);
  KGlobalAccel::self()->setGlobalShortcut(
      a, QKeySequence(Qt::META | Qt::CTRL | Qt::Key_R));

  QAction *picker =
      m_actionCollection->addAction(QStringLiteral("ShowPinPicker"));
  picker->setText(i18n("Show Pin Picker"));
  picker->setProperty("isConfigurationAction", true);
  KGlobalAccel::self()->setGlobalShortcut(
      picker, QKeySequence(Qt::META | Qt::CTRL | Qt::Key_W));

  m_ui.editor->addCollection(m_actionCollection);
}

void ThumbnailAsideEffectConfig::save() {
  KCModule::save();
  m_ui.editor->save();

  // Use native DBus call to notify KWin about the settings change
  QDBusMessage message = QDBusMessage::createMethodCall(
      QStringLiteral("org.kde.KWin"), QStringLiteral("/Effects"),
      QStringLiteral("org.kde.kwin.Effects"),
      QStringLiteral("reconfigureEffect"));

  // Notify using the exact ID compiled in CMake (thumbnailasidefork)
  message.setArguments({QStringLiteral("thumbnailasidefork")});
  QDBusConnection::sessionBus().send(message);
}

} // namespace KWin

#include "moc_thumbnailaside_config.cpp"
#include "thumbnailaside_config.moc"
