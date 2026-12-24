#pragma once

#include "core/config.h"
#include <common-qt/path_input_row.h>
#include <common-qt/path_list_editor.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/settings_dialog_base.h>
#include <common-qt/app_ui_scale.h>
#include <QLineEdit>

// MyMedia settings dialog.

class QPushButton;
class QSpinBox;
class FolderManager;
class SettingsManager;
class RuleBuilderWidget;

class SettingsDialog : public CommonUi::SettingsDialogBase {
  Q_OBJECT
public:
  enum Tab {
    MediaFoldersTab = 0,
    IgnoredHistoryTab,
    OrderingRulesTab,
    GeneralBookmarksTab,
    StreamingTab,
    KindleTab,
    UITab
  };

  explicit SettingsDialog(FolderManager *folderMgr, SettingsManager *settingsMgr, Config *config,
                          QWidget *parent = nullptr, Tab initialTab = MediaFoldersTab);

private:
  void setupUi();
  void save();
  /// The Ordering Rules tab saves on its own button, not on close.
  void saveRules();

  FolderManager *m_folderMgr;
  SettingsManager *m_settingsMgr;
  Config *m_config;

  CommonUi::PathListEditor *m_mediaEditor = nullptr;

  CommonUi::PathListEditor *m_ignoredEditor = nullptr;

  CommonUi::PathInputRow *m_bookmarksPathRow = nullptr;
  CommonUi::ResizableTextEdit *m_scanFoldersEdit = nullptr;
  CommonUi::ResizableTextEdit *m_availableTagsEdit = nullptr;
  QLineEdit *m_watchlistApiUrlEdit = nullptr;
  QLineEdit *m_omdbApiKeyEdit = nullptr;
  CommonUi::PathInputRow *m_booksDirectoryRow = nullptr;
  QLineEdit *m_kindleHostEdit = nullptr;
  QSpinBox *m_kindlePortSpin = nullptr;
  QLineEdit *m_kindleUserEdit = nullptr;
  QLineEdit *m_kindleDocumentsEdit = nullptr;
  QLineEdit *m_jackettUrlEdit = nullptr;
  QLineEdit *m_jackettApiKeyEdit = nullptr;
  QLineEdit *m_rutorUrlEdit = nullptr;
  RuleBuilderWidget *m_ruleBuilder = nullptr;
  QPushButton *m_saveRulesBtn = nullptr;
  CommonUi::UiScaleSelector *m_uiScale = nullptr;
};
