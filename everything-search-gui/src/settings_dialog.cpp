#include "settings_dialog.h"
#include <common-qt/ui.h>
#include "es_core.h"
#include <common-qt/widgets.h>

SettingsDialog::SettingsDialog(QWidget *parent)
    : CommonUi::SettingsDialogBase(QStringLiteral("Everything Search Settings"), parent) {
  resize(760, 580);
  setFooterLabels(QStringLiteral("Save && Apply"), QStringLiteral("Cancel"));
  setSaveGuard([this]() { return saveConfig(); });
  addSaveHandler([this]() {
    CommonUi::saveUiScalePercent(QStringLiteral("everything-search"), m_uiScale->percent());
  });
  setupUi();
  loadFromEngine();
}

void SettingsDialog::setupUi() {
  // Tab 1: Roots & Scanning. The two lists are panes of one field splitter: a
  // pane's grip grows the pane, and the splitter takes the height from its own
  // panes. Stacking them directly on the tab layout made a grown pane taller
  // than its slot, so it painted over the field below it.
  auto *rootsTab = addTab(QStringLiteral("Search Roots"));
  auto *rootsSplitter = addFieldSplitter(rootsTab);

  m_extraRootsEdit = new CommonUi::PathListEditor(
      QStringLiteral("Extra Search Roots (SSD):"),
      QStringLiteral("Additional directories scanned live with fd; missing paths show red"),
      this);
  // Growing a list grows the dialog with it, instead of the layout squeezing
  // the pane back as soon as the grip is released.
  m_extraRootsEdit->setResizeWindowWithView(true);
  rootsSplitter->addWidget(m_extraRootsEdit);
  rootsSplitter->setStretchFactor(0, 1);

  m_symlinkRootsEdit = new CommonUi::PathListEditor(
      QStringLiteral("Follow Symlinks Roots:"),
      QStringLiteral("Directories where fd will follow symlinks (e.g. Wine prefix drives)"), this);
  m_symlinkRootsEdit->setResizeWindowWithView(true);
  rootsSplitter->addWidget(m_symlinkRootsEdit);

  m_changedWithinEdit = new QLineEdit(this);
  m_changedWithinEdit->setPlaceholderText(
      QStringLiteral("e.g. 24h, 7d — empty = auto-detect"));
  addField(rootsTab, QStringLiteral("fd --changed-within override:"), m_changedWithinEdit,
           QStringLiteral("e.g. 24h, 7d — empty = auto-detect"));

  // Tab 2: Exclusions. The three editors are panes of one field splitter, for
  // the same reason as the roots above.
  auto *exclTab = addTab(QStringLiteral("Exclusions"));
  auto *exclSplitter = addFieldSplitter(exclTab);

  m_excludePrefixesEdit = new CommonUi::PathListEditor(
      QStringLiteral("Exclude Path Prefixes (Absolute):"),
      QStringLiteral("Paths never traversed during indexing (e.g. /proc, /sys)"), this);
  m_excludePrefixesEdit->setResizeWindowWithView(true);
  exclSplitter->addWidget(m_excludePrefixesEdit);
  // Every pane claims an equal share of the height the dialog has: the list only
  // reserves two rows, so this is what keeps it as tall as the two text fields
  // beside it, and the handles resize each one on its own.
  exclSplitter->setStretchFactor(0, 1);

  m_excludePatternsEdit = new CommonUi::ResizableTextEdit(
      QStringLiteral("Exclude Globs:"),
      QStringLiteral(
          "Gitignore-style patterns matching path segments (e.g. .cache, **/node_modules)"),
      this);
  m_excludePatternsEdit->setEditorExpands(true);
  // The splitter handle above each pane is the grip for this boundary; a pane
  // grip of its own painted a second dotted line right beside it.
  m_excludePatternsEdit->setResizeGripVisible(false);
  exclSplitter->addWidget(m_excludePatternsEdit);
  exclSplitter->setStretchFactor(1, 1);

  m_deprioritizedFoldersEdit = new CommonUi::ResizableTextEdit(
      QStringLiteral("Deprioritized Folder Names:"),
      QStringLiteral("Folders whose results are dimmed and displayed last (.git, target, dist, etc.)"),
      this);
  m_deprioritizedFoldersEdit->setEditorExpands(true);
  m_deprioritizedFoldersEdit->setResizeGripVisible(false);
  exclSplitter->addWidget(m_deprioritizedFoldersEdit);
  exclSplitter->setStretchFactor(2, 1);

  // Tab 3: HDD Storage. The list is a pane for the same reason as the fields
  // above: its grip grows it, and only a splitter keeps a grown pane in its slot.
  auto *hddTab = addTab(QStringLiteral("HDD Index"));
  auto *hddSplitter = addFieldSplitter(hddTab);

  m_hddRootsEdit = new CommonUi::PathListEditor(
      QStringLiteral("HDD Roots (Rotational Drives):"),
      QStringLiteral("Drives crawled into the warm in-RAM index and never live scanned"), this);
  m_hddRootsEdit->setResizeWindowWithView(true);
  hddSplitter->addWidget(m_hddRootsEdit);

  m_hddIndexPathRow = new CommonUi::PathInputRow(QStringLiteral("Select HDD Index Folder"), this);
  m_hddIndexPathRow->setPlaceholderText(
      QStringLiteral("Leave empty for default (~/.local/share/everything-search)"));
  addField(hddTab, QStringLiteral("HDD Index Database Folder:"), m_hddIndexPathRow);

  // Tab 4: PDF Text. The list is the whole selection: PDFs elsewhere are never
  // read, and clearing it turns the feature off and drops the stored text.
  auto *pdfTab = addTab(QStringLiteral("PDF Text"));
  auto *pdfSplitter = addFieldSplitter(pdfTab);

  m_pdfRootsEdit = new CommonUi::PathListEditor(
      QStringLiteral("PDF Text Directories:"),
      QStringLiteral(
          "PDFs under these folders have their text layer indexed for content: searches. "
          "Scanned PDFs without a text layer are skipped. Folders must already be searched "
          "(Home, Extra or HDD roots)."),
      this);
  m_pdfRootsEdit->setObjectName(QStringLiteral("pdfTextRoots"));
  m_pdfRootsEdit->setResizeWindowWithView(true);
  pdfSplitter->addWidget(m_pdfRootsEdit);

  // Tab 5: UI
  auto *uiTab = addTab(QStringLiteral("UI"));
  m_uiScale = new CommonUi::UiScaleSelector(this);
  m_uiScale->setPercent(CommonUi::loadUiScalePercent(QStringLiteral("everything-search")));
  addField(uiTab, QStringLiteral("UI Scale:"), m_uiScale,
           QStringLiteral("Applies the next time Everything Search starts."));
  uiTab->addStretch(1);
}

void SettingsDialog::loadFromEngine() {
  char *jsonRaw = es_config_get_json();
  if (!jsonRaw)
    return;

  const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(jsonRaw));
  es_string_free(jsonRaw);

  if (!doc.isObject())
    return;
  const QJsonObject obj = doc.object();

  const auto toStringList = [&obj](const char *key) {
    QStringList list;
    for (const auto &v : obj.value(key).toArray()) {
      list.append(v.toString());
    }
    return list;
  };

  m_extraRootsEdit->setPaths(toStringList("extra_roots"));
  m_symlinkRootsEdit->setPaths(toStringList("follow_symlinks_roots"));
  m_excludePrefixesEdit->setPaths(toStringList("exclude_path_prefixes"));
  m_excludePatternsEdit->setItems(toStringList("exclude_patterns"));
  m_deprioritizedFoldersEdit->setItems(toStringList("deprioritized_folder_names"));
  m_hddRootsEdit->setPaths(toStringList("hdd_roots"));
  m_pdfRootsEdit->setPaths(toStringList("pdf_text_roots"));
  m_hddIndexPathRow->setPath(obj.value("hdd_index_path").toString());
  m_changedWithinEdit->setText(obj.value("fd_changed_within").toString());
}

bool SettingsDialog::saveConfig() {
  char *jsonRaw = es_config_get_json();
  QJsonObject obj = jsonRaw ? QJsonDocument::fromJson(QByteArray(jsonRaw)).object() : QJsonObject();
  if (jsonRaw)
    es_string_free(jsonRaw);

  obj["extra_roots"] = QJsonArray::fromStringList(m_extraRootsEdit->paths());
  obj["follow_symlinks_roots"] = QJsonArray::fromStringList(m_symlinkRootsEdit->paths());
  obj["exclude_path_prefixes"] = QJsonArray::fromStringList(m_excludePrefixesEdit->paths());
  obj["exclude_patterns"] = QJsonArray::fromStringList(m_excludePatternsEdit->items());
  obj["deprioritized_folder_names"] =
      QJsonArray::fromStringList(m_deprioritizedFoldersEdit->items());
  obj["hdd_roots"] = QJsonArray::fromStringList(m_hddRootsEdit->paths());
  obj["pdf_text_roots"] = QJsonArray::fromStringList(m_pdfRootsEdit->paths());

  const QString hddPath = m_hddIndexPathRow->path();
  if (!hddPath.isEmpty()) {
    obj["hdd_index_path"] = hddPath;
  } else {
    obj.remove("hdd_index_path");
  }

  const QString cw = m_changedWithinEdit->text().trimmed();
  if (!cw.isEmpty()) {
    obj["fd_changed_within"] = cw;
  } else {
    obj.remove("fd_changed_within");
  }

  const QByteArray jsonBytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
  char *err = nullptr;
  if (!es_config_set_json(jsonBytes.constData(), &err)) {
    const QString errorMsg = err ? QString::fromUtf8(err) : QStringLiteral("Unknown config error");
    es_string_free(err);
    CommonUi::showWarning(this, QStringLiteral("Configuration Error"), errorMsg);
    return false;
  }
  return true;
}
