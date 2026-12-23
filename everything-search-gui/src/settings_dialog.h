#pragma once

#include <common-qt/path_input_row.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/settings_dialog_base.h>
#include <common-qt/app_ui_scale.h>
#include <QLineEdit>

// Everything Search settings dialog.

class SettingsDialog : public CommonUi::SettingsDialogBase {
  Q_OBJECT
public:
  explicit SettingsDialog(QWidget *parent = nullptr);

private:
  void setupUi();
  void loadFromEngine();
  /// Writes the engine config. Returns false (and warns) when the engine
  /// rejects it, which the base's save guard turns into "stay open".
  bool saveConfig();

  CommonUi::PathListEditor *m_extraRootsEdit = nullptr;
  CommonUi::PathListEditor *m_symlinkRootsEdit = nullptr;
  CommonUi::PathListEditor *m_excludePrefixesEdit = nullptr;
  CommonUi::ResizableTextEdit *m_excludePatternsEdit = nullptr;
  CommonUi::PathListEditor *m_hddRootsEdit = nullptr;
  CommonUi::PathListEditor *m_pdfRootsEdit = nullptr;
  CommonUi::UiScaleSelector *m_uiScale = nullptr;
  CommonUi::ResizableTextEdit *m_deprioritizedFoldersEdit = nullptr;
  CommonUi::PathInputRow *m_hddIndexPathRow = nullptr;
  QLineEdit *m_changedWithinEdit = nullptr;
};
