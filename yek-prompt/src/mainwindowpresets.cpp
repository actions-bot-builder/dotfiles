#include "mainwindow.h"

#include "mainwindow_internal.h"
#include "preset_command.h"

#include <common-qt/ui.h>
#include <common-qt/extended_selection.h>
#include <common-qt/widgets.h>

#include <QListWidget>

void MainWindow::populatePresetsList() {
  const QString current = !m_currentPresetName.isEmpty()
                              ? m_currentPresetName
                              : (m_presetsList->currentItem()
                                     ? m_presetsList->currentItem()->data(Qt::UserRole).toString()
                                     : QString());
  m_presetsList->clear();

  for (const Preset &p : m_config.presets) {
    auto *item = new QListWidgetItem(p.name, m_presetsList);
    item->setData(Qt::UserRole, p.name);
    if (p.name == m_currentPresetName) {
      item->setForeground(CommonUi::themeColor(CommonUi::ColorRole::Accent));
    }
    if (p.name == current) {
      m_presetsList->setCurrentItem(item);
    }
  }

  updateRightPaneSizes();
}

void MainWindow::updateRightPaneSizes() {
  if (!m_rightSplitter || !m_presetsList || !m_treePreviewEdit) {
    return;
  }

  const int rowHeight = m_presetsList->count() > 0 ? m_presetsList->sizeHintForRow(0) : 24;
  const int presetsContent =
      m_presetsList->count() * rowHeight + 2 * m_presetsList->frameWidth() + 6;
  const int treeContent =
      static_cast<int>(m_treePreviewEdit->document()->documentLayout()->documentSize().height()) +
      2 * m_treePreviewEdit->frameWidth() + 6;

  const int available = m_rightSplitter->height() - m_rightSplitter->handleWidth();
  if (available <= 0) {
    m_rightSplitter->setSizes({presetsContent, qMax(treeContent, 60)});
    return;
  }

  // Presets get exactly the height they need (no scrolling), the tree preview takes the rest.
  const int presetsHeight = qMin(presetsContent, qMax(60, available - 140));
  m_rightSplitter->setSizes({presetsHeight, qMax(60, available - presetsHeight)});
}

void MainWindow::onPresetDoubleClicked(QListWidgetItem *item) {
  if (item) {
    selectPreset(item->data(Qt::UserRole).toString());
  }
}

void MainWindow::setCurrentPreset(const QString &presetName) {
  m_currentPresetName = presetName;
  highlightPreset(presetName);
}

void MainWindow::highlightPreset(const QString &presetName) {
  if (!m_presetsList)
    return;
  for (int row = 0; row < m_presetsList->count(); ++row) {
    auto *item = m_presetsList->item(row);
    if (item->data(Qt::UserRole).toString() == presetName) {
      m_presetsList->setCurrentRow(row);
      item->setForeground(CommonUi::themeColor(CommonUi::ColorRole::Accent));
    } else {
      item->setForeground(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
    }
  }
}

void MainWindow::selectPresetPaths(const QStringList &paths) {
  addPaths(paths);
  QSet<QString> keys;
  for (const QString &p : paths) {
    keys.insert(expandPath(p));
  }
  m_extendedSelection->setSelectedKeys(keys);
  updateTreePreview();
  updateGeneratedCommand();
  updateStatusBar();
  scheduleTokenCount();
}

void MainWindow::selectPreset(const QString &presetName) {
  auto it = std::find_if(m_config.presets.begin(), m_config.presets.end(),
                         [&presetName](const Preset &p) { return p.name == presetName; });

  if (it != m_config.presets.end()) {
    m_currentPresetName = it->name;
    selectPresetPaths(it->paths);
    highlightPreset(it->name);
    setStatus(QString("Loaded preset '%1' (%2 paths)").arg(it->name).arg(it->paths.size()), false);
  }
}

QStringList MainWindow::pathsToSave() const {
  QStringList paths;
  if (!m_selectedPaths.isEmpty()) {
    paths = m_selectedPaths.values();
  } else {
    for (const auto &it : m_model->items()) {
      paths.append(it.fullPath);
    }
  }
  std::sort(paths.begin(), paths.end());
  return paths;
}

void MainWindow::savePreset() {
  if (!m_currentPresetName.isEmpty()) {
    auto it = std::find_if(m_config.presets.begin(), m_config.presets.end(),
                           [this](const Preset &p) { return p.name == m_currentPresetName; });
    if (it != m_config.presets.end()) {
      overridePreset(m_currentPresetName);
      return;
    }
  }

  if (m_presetsList && m_presetsList->currentItem()) {
    const QString name = m_presetsList->currentItem()->data(Qt::UserRole).toString();
    auto it = std::find_if(m_config.presets.begin(), m_config.presets.end(),
                           [&name](const Preset &p) { return p.name == name; });
    if (it != m_config.presets.end()) {
      overridePreset(name);
      return;
    }
  }

  saveAsPreset();
}

void MainWindow::overridePreset(const QString &presetName) {
  auto it = std::find_if(m_config.presets.begin(), m_config.presets.end(),
                         [&presetName](const Preset &p) { return p.name == presetName; });

  if (it == m_config.presets.end()) {
    saveAsPreset();
    return;
  }

  const QStringList paths = pathsToSave();
  if (paths.isEmpty()) {
    setStatus("No paths to save in preset", true);
    return;
  }

  const QStringList oldPaths = it->paths;
  if (oldPaths == paths) {
    setStatus(
        QString("Preset '%1' already up to date (%2 paths)").arg(presetName).arg(paths.size()),
        false);
    return;
  }

  const int index = static_cast<int>(std::distance(m_config.presets.begin(), it));
  it->paths = paths;
  saveConfig(m_config);
  m_currentPresetName = presetName;
  populatePresetsList();
  highlightPreset(presetName);

  setStatus(QString("Updated preset '%1' (%2 paths)").arg(presetName).arg(paths.size()), false);

  m_undoStack->push(new PresetCommand(this, PresetCommand::Overwrite, presetName, oldPaths, paths,
                                      index, presetName, presetName,
                                      QString("Update preset '%1'").arg(presetName)));
}

void MainWindow::saveAsPreset() {
  const QStringList paths = pathsToSave();
  if (paths.isEmpty()) {
    setStatus("No paths to save in preset", true);
    return;
  }

  QString name;
  while (true) {
    bool ok = false;
    name = QInputDialog::getText(this, "Save preset as", "Preset name:", QLineEdit::Normal,
                                 QString(), &ok)
               .trimmed();
    if (!ok) {
      return;
    }
    if (name.isEmpty()) {
      CommonUi::showWarning(this, QStringLiteral("Save preset"),
                            QStringLiteral("Preset name cannot be empty."));
      continue;
    }
    const bool collides = std::any_of(m_config.presets.begin(), m_config.presets.end(),
                                      [&name](const Preset &p) { return p.name == name; });
    if (collides) {
      if (CommonUi::askConfirmation(
              this, QStringLiteral("Preset exists"),
              QStringLiteral("A preset named '%1' already exists. Overwrite it?").arg(name),
              QStringLiteral("Overwrite"))) {
        overridePreset(name);
        return;
      }
      continue;
    }
    break;
  }

  const QString oldCurrent = m_currentPresetName;
  const int newIndex = static_cast<int>(m_config.presets.size());
  m_config.presets.append(Preset{name, paths});
  saveConfig(m_config);
  m_currentPresetName = name;
  populatePresetsList();
  highlightPreset(name);

  setStatus(QString("Saved preset '%1' (%2 paths)").arg(name).arg(paths.size()), false);

  m_undoStack->push(new PresetCommand(this, PresetCommand::Add, name, QStringList(), paths,
                                      newIndex, oldCurrent, name,
                                      QString("Save preset '%1'").arg(name)));
}

void MainWindow::deletePreset() {
  QListWidgetItem *item = m_presetsList->currentItem();
  if (!item) {
    setStatus("Select a preset to delete", true);
    return;
  }

  const QString name = item->data(Qt::UserRole).toString();
  auto it = std::find_if(m_config.presets.begin(), m_config.presets.end(),
                         [&name](const Preset &p) { return p.name == name; });
  if (it == m_config.presets.end()) {
    setStatus(QString("Preset '%1' not found").arg(name), true);
    return;
  }

  if (!CommonUi::askConfirmation(
          this, QStringLiteral("Delete preset"),
          QStringLiteral("Delete preset '%1'?").arg(name), QStringLiteral("Delete"),
          /*destructive=*/true)) {
    return;
  }

  const int index = static_cast<int>(std::distance(m_config.presets.begin(), it));
  const QStringList oldPaths = it->paths;
  const QString oldCurrent = m_currentPresetName;
  const QString newCurrent = (m_currentPresetName == name) ? QString() : m_currentPresetName;

  m_config.presets.erase(it);
  saveConfig(m_config);
  m_currentPresetName = newCurrent;
  populatePresetsList();

  setStatus(QString("Deleted preset '%1'").arg(name), false);

  m_undoStack->push(new PresetCommand(this, PresetCommand::Delete, name, oldPaths, QStringList(),
                                      index, oldCurrent, newCurrent,
                                      QString("Delete preset '%1'").arg(name)));
}

void MainWindow::applyPresetPaths(const QString &name, const QStringList &paths) {
  for (Preset &p : m_config.presets) {
    if (p.name == name) {
      p.paths = paths;
      break;
    }
  }
  saveConfig(m_config);
  populatePresetsList();
  highlightPreset(name);
}

void MainWindow::insertPresetDirect(int index, const QString &name, const QStringList &paths) {
  int idx = qBound(0, index, static_cast<int>(m_config.presets.size()));
  m_config.presets.insert(idx, Preset{name, paths});
  saveConfig(m_config);
  populatePresetsList();
  highlightPreset(name);
}

void MainWindow::removePresetDirect(const QString &name) {
  m_config.presets.removeIf([&name](const Preset &p) { return p.name == name; });
  saveConfig(m_config);
  populatePresetsList();
}
