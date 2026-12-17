#include "core/settingsdialog.h"
#include <common-qt/ui.h>
#include "media/foldermanager.h"
#include "watchlist/rulebuilderwidget.h"
#include "core/settingsmanager.h"

#include <common-qt/path_utils.h>

#include <common-qt/widgets.h>

#include <QSpinBox>
#include <utility>

SettingsDialog::SettingsDialog(FolderManager *folderMgr, SettingsManager *settingsMgr,
                               Config *config, QWidget *parent, Tab initialTab)
    : CommonUi::SettingsDialogBase(QStringLiteral("MyMedia Settings"), parent),
      m_folderMgr(folderMgr), m_settingsMgr(settingsMgr), m_config(config) {
  resize(960, 600);
  setFooterLabels(QStringLiteral("Close"), QString());
  saveButton()->setObjectName(QStringLiteral("settingsCloseBtn"));

  auto *autoSaveNotice =
      new QLabel(QStringLiteral("Changes auto-save on close; Ordering Rules has its own Save button"),
                 this);
  CommonUi::setStyleVariant(autoSaveNotice, CommonUi::StyleVariant::Muted);
  QFont autoSaveFont = autoSaveNotice->font();
  autoSaveFont.setItalic(true);
  autoSaveNotice->setFont(autoSaveFont);
  addFooterWidget(autoSaveNotice);

  addSaveHandler([this] { save(); });
  setupUi();

  tabs()->setCurrentIndex(initialTab);
}

void SettingsDialog::setupUi() {
  auto *mediaTabLayout = addTab(QStringLiteral("Media Folders"));

  m_mediaEditor = new CommonUi::PathListEditor(
      QStringLiteral("Marked Media Folders:"),
      QStringLiteral("Folders scanned for videos and matched against your Watchlist.\n"
                     "Missing folders are highlighted in red and can be pruned."),
      this);
  m_mediaEditor->input()->setObjectName("addMediaFolderEdit");
  m_mediaEditor->setPlaceholderText("Enter folder path (e.g. /media/movies or ~/Videos)…");
  m_mediaEditor->setBrowseDialogTitle("Select Media Folder");
  m_mediaEditor->setPaths(m_folderMgr->allFolders());
  mediaTabLayout->addWidget(m_mediaEditor, 1);

  auto *ignoredTabLayout = addTab(QStringLiteral("Ignored Folders"));

  m_ignoredEditor = new CommonUi::PathListEditor(
      QStringLiteral("Ignored Folders (Excluded from Recent History):"),
      QStringLiteral("Folders excluded from recent history. Subfolders are also ignored.\n"
                     "Missing folders are highlighted in red and can be pruned."),
      this);
  m_ignoredEditor->input()->setObjectName("addIgnoredFolderEdit");
  m_ignoredEditor->setPlaceholderText("Enter folder path (e.g. /path/to/ignore or ~/Downloads)…");
  m_ignoredEditor->setBrowseDialogTitle("Select Ignored Folder");
  m_ignoredEditor->setPaths(m_settingsMgr->ignoredFolders());
  ignoredTabLayout->addWidget(m_ignoredEditor, 1);

  auto *rulesTabLayout = addTab(QStringLiteral("Ordering Rules"));
  m_ruleBuilder = new RuleBuilderWidget(this);
  rulesTabLayout->addWidget(m_ruleBuilder, 1);

  // Rules are the one tab that does not write on close: the builder holds an
  // undo history and a review step, so it saves when the user says so.
  auto *rulesBtnRow = new QHBoxLayout();
  rulesBtnRow->addStretch(1);
  m_saveRulesBtn = new CommonUi::SmallButton(QStringLiteral("Save Rules"), this);
  m_saveRulesBtn->setObjectName(QStringLiteral("saveOrderingRulesButton"));
  m_saveRulesBtn->setToolTip(QStringLiteral("Write the ordering rules to watchlist_rules.json"));
  CommonUi::setStyleVariant(m_saveRulesBtn, CommonUi::StyleVariant::Success);
  connect(m_saveRulesBtn, &QPushButton::clicked, this, &SettingsDialog::saveRules);
  connect(m_ruleBuilder, &RuleBuilderWidget::validityChanged, m_saveRulesBtn,
          &QWidget::setEnabled);
  m_saveRulesBtn->setEnabled(m_ruleBuilder->validationError().isEmpty());
  rulesBtnRow->addWidget(m_saveRulesBtn);
  rulesTabLayout->addLayout(rulesBtnRow);

  auto *generalLayout = addTab(QStringLiteral("General && Bookmarks"));

  m_watchlistApiUrlEdit = new QLineEdit(m_config->watchlistApiUrl, this);
  m_watchlistApiUrlEdit->setPlaceholderText(QStringLiteral("http://127.0.0.1:8787/api"));
  addField(generalLayout, QStringLiteral("Watchlist Server API URL:"), m_watchlistApiUrlEdit);

  m_omdbApiKeyEdit = new QLineEdit(m_config->omdbApiKey, this);
  m_omdbApiKeyEdit->setObjectName(QStringLiteral("omdbApiKeyEdit"));
  m_omdbApiKeyEdit->setPlaceholderText(QStringLiteral("Your OMDb API key (optional)"));
  auto *omdbApiKeyField = addField(
      generalLayout, QStringLiteral("OMDb API Key (used by the watchlistd):"), m_omdbApiKeyEdit,
      QStringLiteral("Enter your own OMDb API key. Without it, OMDb synopsis and metadata "
                     "lookups are unavailable. This key is stored in your private "
                     "dotfiles/.env file."));
  omdbApiKeyField->setObjectName(QStringLiteral("omdbApiKeyField"));

  m_booksDirectoryRow =
      addPathRow(generalLayout, QStringLiteral("Local Books Directory (EPUB / PDF matching):"),
                 QStringLiteral("Select Books Directory"));
  m_booksDirectoryRow->setPlaceholderText("e.g. ~/OneDrive/Books");
  m_booksDirectoryRow->setPath(m_config->resolvedBooksDirectory());

  m_annasArchiveMirrorEdit = new QLineEdit(m_config->annasArchiveMirror, this);
  m_annasArchiveMirrorEdit->setPlaceholderText("https://annas-archive.li");
  addField(generalLayout, QStringLiteral("Anna's Archive Mirror:"), m_annasArchiveMirrorEdit);

  m_availableTagsEdit = new CommonUi::ResizableTextEdit(
      QStringLiteral("Available Watchlist Tags (one per line):"), QString(), this);
  m_availableTagsEdit->editor()->setObjectName("availableTagsEdit");
  m_availableTagsEdit->setItems(m_config->availableTags);
  m_availableTagsEdit->setEditorHeight(70);
  generalLayout->addWidget(m_availableTagsEdit);

  m_bookmarksPathRow = addPathRow(generalLayout, QStringLiteral("Chrome Bookmarks File Path:"),
                                  QStringLiteral("Select Chrome Bookmarks File"),
                                  QStringLiteral("JSON files (*.json);;All files (*)"));
  m_bookmarksPathRow->setPath(m_config->bookmarksPath);

  m_scanFoldersEdit = new CommonUi::ResizableTextEdit(
      QStringLiteral("Bookmark Scan Folders for IMDb Importer (one per line):"), QString(), this);
  m_scanFoldersEdit->editor()->setObjectName("scanFoldersEdit");
  m_scanFoldersEdit->setPlaceholderText("e.g. ~/OneDrive/Bookmarks");
  m_scanFoldersEdit->setItems(m_config->bookmarkScanFolders);
  m_scanFoldersEdit->setEditorHeight(70);
  generalLayout->addWidget(m_scanFoldersEdit);

  generalLayout->addStretch(1);

  auto *streamingLayout = addTab(QStringLiteral("Streaming"));
  addHintLabel(streamingLayout,
               QStringLiteral(
                   "watchlistd streams torrents itself. It keeps a bounded piece cache in RAM "
                   "(128 MB by default) and writes no video bytes to disk, so playback never "
                   "wears the SSD and RAM use cannot grow with the file size. Shortly after the "
                   "player closes, the daemon releases the cached pieces and returns the memory to "
                   "the OS while keeping the release's file list available. Set "
                   "WATCHLISTD_TORRENT_CACHE_MB in the watchlistd unit to change the cache size; "
                   "the API address is the watchlist API URL on the General tab. The Stream "
                   "window also searches The Pirate Bay and Nyaa without any setup, plus "
                   "every configured Jackett indexer and Rutor; an empty Rutor mirror "
                   "disables Rutor."));

  m_jackettUrlEdit = new QLineEdit(m_config->jackettUrl, this);
  m_jackettUrlEdit->setObjectName(QStringLiteral("jackettUrlEdit"));
  m_jackettUrlEdit->setPlaceholderText(QStringLiteral("http://127.0.0.1:9117"));
  addField(streamingLayout, QStringLiteral("Jackett URL:"), m_jackettUrlEdit);

  m_jackettApiKeyEdit = new QLineEdit(m_config->jackettApiKey, this);
  m_jackettApiKeyEdit->setObjectName(QStringLiteral("jackettApiKeyEdit"));
  m_jackettApiKeyEdit->setEchoMode(QLineEdit::Password);
  m_jackettApiKeyEdit->setPlaceholderText(QStringLiteral("Jackett API key"));
  addField(streamingLayout, QStringLiteral("Jackett API Key:"), m_jackettApiKeyEdit,
           QStringLiteral("Find it in Jackett's dashboard. Searching uses every configured "
                          "indexer. This key is stored in your private dotfiles/.env "
                          "file."));

  m_rutorUrlEdit = new QLineEdit(m_config->rutorUrl, this);
  m_rutorUrlEdit->setObjectName(QStringLiteral("rutorUrlEdit"));
  m_rutorUrlEdit->setPlaceholderText(QStringLiteral("https://rutor.info"));
  addField(streamingLayout, QStringLiteral("Rutor Mirror:"), m_rutorUrlEdit);

  streamingLayout->addStretch(1);

  auto *kindleLayout = addTab(QStringLiteral("Kindle"));
  auto *kindleNote = new QLabel(
      QStringLiteral(
          "Books are imported from the watchlist's Kindle button: the device's book list and "
          "KOReader's reading progress are read over SSH. Files are never copied off the device."),
      this);
  kindleNote->setWordWrap(true);
  CommonUi::setStyleVariant(kindleNote, CommonUi::StyleVariant::Muted);
  kindleLayout->addWidget(kindleNote);

  m_kindleHostEdit = new QLineEdit(m_config->kindleHost, this);
  m_kindleHostEdit->setObjectName("kindleHostEdit");
  m_kindleHostEdit->setPlaceholderText(QStringLiteral("kindle"));
  addField(kindleLayout, QStringLiteral("Kindle SSH Host:"), m_kindleHostEdit,
           QStringLiteral("A Host entry from ~/.ssh/config works here, e.g. kindle."));

  m_kindlePortSpin = new QSpinBox(this);
  m_kindlePortSpin->setObjectName("kindlePortSpin");
  m_kindlePortSpin->setRange(1, 65535);
  m_kindlePortSpin->setValue(m_config->kindlePort);
  addField(kindleLayout, QStringLiteral("SSH Port:"), m_kindlePortSpin);

  m_kindleUserEdit = new QLineEdit(m_config->kindleUser, this);
  m_kindleUserEdit->setObjectName("kindleUserEdit");
  m_kindleUserEdit->setPlaceholderText(QStringLiteral("root"));
  addField(kindleLayout, QStringLiteral("SSH User:"), m_kindleUserEdit);

  m_kindleDocumentsEdit = new QLineEdit(m_config->kindleDocumentsDir, this);
  m_kindleDocumentsEdit->setObjectName("kindleDocumentsEdit");
  m_kindleDocumentsEdit->setPlaceholderText(QStringLiteral("/mnt/us/documents"));
  addField(kindleLayout, QStringLiteral("Books Folder on the Device:"), m_kindleDocumentsEdit,
           QStringLiteral("Where KOReader keeps the books; its .sdr folders hold the progress."));
  kindleLayout->addStretch(1);

  auto *uiLayout = addTab(QStringLiteral("UI"));
  m_uiScale = new CommonUi::UiScaleSelector(this);
  m_uiScale->setPercent(CommonUi::loadUiScalePercent(QStringLiteral("mymedia")));
  addField(uiLayout, QStringLiteral("UI Scale:"), m_uiScale,
           QStringLiteral("Applies the next time MyMedia starts."));
  uiLayout->addStretch(1);
}

void SettingsDialog::saveRules() {
  if (!m_ruleBuilder) {
    return;
  }
  // The builder refuses invalid rules instead of writing rules the next load
  // would drop, so a failure keeps the tab open with its edits.
  if (!m_ruleBuilder->saveChanges()) {
    CommonUi::showWarning(this, QStringLiteral("Rules not saved"),
                          m_ruleBuilder->validationError());
  }
}

void SettingsDialog::save() {
  bool failed = false;

  QStringList mediaPaths;
  const QStringList editorMediaPaths = m_mediaEditor->paths();
  for (const QString &p : std::as_const(editorMediaPaths)) {
    if (!mediaPaths.contains(p))
      mediaPaths.append(p);
  }
  if (!m_folderMgr->setAllFolders(mediaPaths)) {
    CommonUi::showWarning(this, QStringLiteral("Media folders not saved"),
                          QStringLiteral("The marked folders file could not be updated. "
                                         "Existing data was preserved."));
    failed = true;
  }

  QStringList cleanedIgnored;
  const QStringList editorIgnoredPaths = m_ignoredEditor->paths();
  for (const QString &raw : std::as_const(editorIgnoredPaths)) {
    const QString p = CommonUi::PathUtils::expandHome(raw);
    if (!p.isEmpty() && !cleanedIgnored.contains(p)) {
      cleanedIgnored.append(p);
    }
  }
  if (!m_settingsMgr->setIgnoredFolders(cleanedIgnored)) {
    CommonUi::showWarning(this, QStringLiteral("Ignored folders not saved"),
                          QStringLiteral("The ignored folders file could not be updated. "
                                         "Existing data was preserved."));
    failed = true;
  }

  if (m_config) {
    m_config->bookmarksPath = m_bookmarksPathRow->path();

    QStringList cleanScan;
    const QStringList scanFolderItems = m_scanFoldersEdit->items();
    for (const QString &s : std::as_const(scanFolderItems)) {
      if (!cleanScan.contains(s))
        cleanScan.append(s);
    }
    m_config->bookmarkScanFolders = cleanScan;
    m_config->availableTags =
        CommonUi::sortTagList(CommonUi::normalizeTags(m_availableTagsEdit->items()));
    m_config->watchlistApiUrl = m_watchlistApiUrlEdit->text().trimmed();
    m_config->omdbApiKey = m_omdbApiKeyEdit->text().trimmed();
    m_config->booksDirectory = m_booksDirectoryRow->path();
    m_config->annasArchiveMirror = m_annasArchiveMirrorEdit->text().trimmed();
    m_config->kindleHost = m_kindleHostEdit->text().trimmed();
    m_config->kindlePort = m_kindlePortSpin->value();
    m_config->kindleUser = m_kindleUserEdit->text().trimmed();
    m_config->kindleDocumentsDir = m_kindleDocumentsEdit->text().trimmed();
    m_config->jackettUrl = m_jackettUrlEdit->text().trimmed();
    m_config->jackettApiKey = m_jackettApiKeyEdit->text().trimmed();
    m_config->rutorUrl = m_rutorUrlEdit->text().trimmed();
    if (!m_config->save()) {
      CommonUi::showWarning(this, QStringLiteral("Settings not saved"),
                            QStringLiteral("config.json could not be written, or it was "
                                           "updated by a newer build. Your changes are kept "
                                           "in this window."));
      failed = true;
    }
  }

  if (m_uiScale) {
    if (!CommonUi::saveUiScalePercent(QStringLiteral("mymedia"), m_uiScale->percent())) {
      CommonUi::showWarning(this, QStringLiteral("UI scale not saved"),
                            QStringLiteral("ui.json could not be written. Your choice is kept "
                                           "in this window."));
      failed = true;
    }
  }

  if (failed) {
    markSaveFailed();
  }
}
