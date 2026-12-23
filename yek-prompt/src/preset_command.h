#pragma once

#include "mainwindow.h"

#include <QUndoCommand>

// Builds preset commands and command line arguments.

class PresetCommand : public QUndoCommand {
public:
  enum Action { Overwrite, Add, Delete };

  PresetCommand(MainWindow *window, Action action, QString name, QStringList oldPaths,
                QStringList newPaths, int oldIndex, QString oldCurrentPreset,
                QString newCurrentPreset, const QString &text)
      : QUndoCommand(text), m_window(window), m_action(action), m_name(std::move(name)),
        m_oldPaths(std::move(oldPaths)), m_newPaths(std::move(newPaths)), m_oldIndex(oldIndex),
        m_oldCurrentPreset(std::move(oldCurrentPreset)),
        m_newCurrentPreset(std::move(newCurrentPreset)) {}

  void undo() override {
    if (!m_window)
      return;
    switch (m_action) {
    case Overwrite:
      m_window->applyPresetPaths(m_name, m_oldPaths);
      m_window->selectPresetPaths(m_oldPaths);
      m_window->setCurrentPreset(m_oldCurrentPreset);
      m_window->setStatus(QString("Undid: %1").arg(text()), false);
      break;
    case Add:
      m_window->removePresetDirect(m_name);
      m_window->setCurrentPreset(m_oldCurrentPreset);
      m_window->setStatus(QString("Undid: %1").arg(text()), false);
      break;
    case Delete:
      m_window->insertPresetDirect(m_oldIndex, m_name, m_oldPaths);
      m_window->setCurrentPreset(m_oldCurrentPreset);
      m_window->setStatus(QString("Undid: %1").arg(text()), false);
      break;
    }
  }

  void redo() override {
    if (!m_window)
      return;
    if (m_first) {
      m_first = false;
      return;
    }
    switch (m_action) {
    case Overwrite:
      m_window->applyPresetPaths(m_name, m_newPaths);
      m_window->selectPresetPaths(m_newPaths);
      m_window->setCurrentPreset(m_newCurrentPreset);
      m_window->setStatus(QString("Redid: %1").arg(text()), false);
      break;
    case Add:
      m_window->insertPresetDirect(m_oldIndex, m_name, m_newPaths);
      m_window->setCurrentPreset(m_newCurrentPreset);
      m_window->setStatus(QString("Redid: %1").arg(text()), false);
      break;
    case Delete:
      m_window->removePresetDirect(m_name);
      m_window->setCurrentPreset(m_newCurrentPreset);
      m_window->setStatus(QString("Redid: %1").arg(text()), false);
      break;
    }
  }

private:
  MainWindow *m_window = nullptr;
  Action m_action;
  QString m_name;
  QStringList m_oldPaths;
  QStringList m_newPaths;
  int m_oldIndex = -1;
  QString m_oldCurrentPreset;
  QString m_newCurrentPreset;
  bool m_first = true;
};
