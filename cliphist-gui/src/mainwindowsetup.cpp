#include "mainwindow.h"

#include "cliplistmodel.h"

#include <common-qt/design_tokens.h>
#include <common-qt/ui.h>
#include <common-qt/syntax_highlighter.h>
#include <common-qt/widgets.h>

#include <QPlainTextEdit>
#include <QTabBar>

namespace {

const QKeySequence kShortcutFocusSearch(QStringLiteral("Ctrl+F"));
const QKeySequence kShortcutPinnedFilter(QStringLiteral("Ctrl+1"));
const QKeySequence kShortcutCaseSensitive(QStringLiteral("Ctrl+2"));
const QKeySequence kShortcutRegexSearch(QStringLiteral("Ctrl+3"));
const QKeySequence kShortcutTogglePinned(QStringLiteral("Ctrl+P"));

QString cliphistSearchHelpHtml() {
    // A QLabel's rich text is not run through themedQss(), so the type scale,
    // spacing and ink are resolved here instead of leaving literal @tokens
    // that never expand.
    return QStringLiteral(R"HTML(
<style>
  body { font-size: %1px; }
  h3 { margin: 0 0 %2px 0; font-size: %3px; }
  table { border-spacing: 0 %4px; }
  td:first-child { padding-right: %5px; white-space: nowrap; }
  code { font-family: "%6"; }
  .hint { color: %7; }
</style>)")
        .arg(CommonUi::scalePx(CommonUi::DesignTokens::FontSize::StepSm))
        .arg(CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space6))
        .arg(CommonUi::scalePx(CommonUi::DesignTokens::FontSize::StepBase))
        .arg(CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space4))
        .arg(CommonUi::scalePx(12))
        .arg(CommonUi::codeFontFamily())
        .arg(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText).name())
        + QStringLiteral(R"HTML(
<h3>Search filters</h3>
<h3>Search filters</h3>
<table>
  <tr><td><code>foo bar</code></td><td>entries containing both words</td></tr>
  <tr><td><code>"my text"</code></td><td>exact phrase match</td></tr>
  <tr><td><code>not:word</code></td><td>exclude entries containing <code>word</code></td></tr>
  <tr><td><code>not:"my text"</code></td><td>exclude entries containing exact phrase</td></tr>
  <tr><td><code>type:text</code></td><td>text entries only</td></tr>
  <tr><td><code>type:image</code></td><td>image entries only</td></tr>
  <tr><td><code>type:song</code></td><td>Spotify or SoundCloud song URLs</td></tr>
</table>
<p class="hint">Ctrl+1 pinned · Ctrl+2 case sensitive · Ctrl+3 regex ·
F1 all shortcuts</p>
)HTML");
}
const QKeySequence kShortcutReload(QStringLiteral("Ctrl+R"));
const QKeySequence kShortcutFullscreenPreview(Qt::Key_Space);
const QKeySequence kShortcutHelp(QStringLiteral("F1"));


/// "987B", "100K", "1.5M", "10M": two decimals below 10, one below 100, none
/// above, with trailing zeros trimmed so 1048576 reads "1M", not "1.00M".

static int idleTimeoutMs() {
    bool ok = false;
    const int value = qEnvironmentVariableIntValue("CLIPHIST_GUI_IDLE_TIMEOUT_MS", &ok);
    return ok ? value : 0;
}

} // namespace

void ClipHistBrowser::setupUi() {
    setWindowTitle("Clipboard History");
    resize(1000, 650);
  
    auto *rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(CommonUi::Spacing::Sm, CommonUi::Spacing::Sm,
                                   CommonUi::Spacing::Sm, CommonUi::Spacing::Sm);
    rootLayout->setSpacing(CommonUi::Spacing::Sm);

    setupSearchBar();
    setupTimers();
    setupShortcuts();
    setupList();
    setupPreviewPane();

    rootLayout->addWidget(m_masterDetail, 1);
    setupTabOrder();
}

void ClipHistBrowser::setupSearchBar() {
    m_masterDetail = new CommonUi::MasterDetailView(this);
    m_masterDetail->setSearchPlaceholder("Type to search all clipboard history…");
    m_masterDetail->setFilterDebounceInterval(CommonUi::DesignTokens::Motion::DurationHoverMs);
    connect(m_masterDetail, &CommonUi::MasterDetailView::filterChanged, this,
            [this](const QString &) { applyFilter(); });

    m_historyTimer = new QTimer(this);
    m_historyTimer->setSingleShot(true);
    m_historyTimer->setInterval(2000);
    connect(m_historyTimer, &QTimer::timeout, this,
            [this]() { rememberQuery(m_search->text()); });

    m_search = m_masterDetail->searchEdit();
    m_search->setObjectName("searchEdit");
    m_search->installEventFilter(this);
    if (auto *searchBar = m_masterDetail->searchBar()) {
        searchBar->setGrammarPrefixes({QStringLiteral("not:"), QStringLiteral("type:")});
        searchBar->setHelpHtml(cliphistSearchHelpHtml());
        searchBar->setHistoryCompletionEnabled(true);
        searchBar->setHistoryEntries(loadQueryHistory());
    }

    m_pinnedFilterButton = new QCheckBox(QStringLiteral("Pinned items"), this);
    m_pinnedFilterButton->setObjectName("pinnedFilterButton");
    m_pinnedFilterButton->setCheckable(true);
    m_pinnedFilterButton->setCursor(Qt::PointingHandCursor);
    m_pinnedFilterButton->setToolTip(
        QStringLiteral("Toggle showing only pinned items (%1)")
            .arg(CommonUi::ShortcutMap::keyLabel(kShortcutPinnedFilter)));
    m_pinnedFilterButton->installEventFilter(this);
    connect(m_pinnedFilterButton, &QCheckBox::toggled, this,
            &ClipHistBrowser::onPinnedFilterToggled);

    m_caseSensitiveCheck = new QCheckBox(QStringLiteral("Case sensitive search"), this);
    m_caseSensitiveCheck->setObjectName(QStringLiteral("caseSensitiveCheck"));
    m_caseSensitiveCheck->setCursor(Qt::PointingHandCursor);
    m_caseSensitiveCheck->setToolTip(
        QStringLiteral("Match exact letter case (%1)")
            .arg(CommonUi::ShortcutMap::keyLabel(kShortcutCaseSensitive)));
    m_caseSensitiveCheck->installEventFilter(this);
    connect(m_caseSensitiveCheck, &QCheckBox::toggled, this,
            &ClipHistBrowser::onCaseSensitiveToggled);

    m_regexCheck = new QCheckBox(QStringLiteral("Regex search"), this);
    m_regexCheck->setObjectName(QStringLiteral("regexCheck"));
    m_regexCheck->setCursor(Qt::PointingHandCursor);
    m_regexCheck->setToolTip(
        QStringLiteral("Interpret search terms as regular expressions (%1)")
            .arg(CommonUi::ShortcutMap::keyLabel(kShortcutRegexSearch)));
    m_regexCheck->installEventFilter(this);
    connect(m_regexCheck, &QCheckBox::toggled, this,
            &ClipHistBrowser::onRegexSearchToggled);

    auto *settingsButton = new QPushButton(QStringLiteral("Settings"), this);
    settingsButton->setObjectName(QStringLiteral("settingsButton"));
    settingsButton->setIcon(CommonUi::Icons::settings());
    settingsButton->setToolTip(QStringLiteral("Open UI settings"));
    settingsButton->setCursor(Qt::PointingHandCursor);
    m_masterDetail->addSearchWidget(settingsButton);
    connect(settingsButton, &QPushButton::clicked, this, &ClipHistBrowser::openUiSettings);

    auto *shortcutHelp = new QLabel(
        QStringLiteral("Press %1 to toggle fullscreen preview")
            .arg(CommonUi::ShortcutMap::keyLabel(kShortcutFullscreenPreview)),
        m_masterDetail);
    shortcutHelp->setObjectName(QStringLiteral("shortcutHelpLabel"));
    CommonUi::setStyleVariant(shortcutHelp, CommonUi::StyleVariant::Hint);

    auto *filterHelpRow = new QWidget(m_masterDetail);
    auto *filterHelpLayout = new QHBoxLayout(filterHelpRow);
    filterHelpLayout->setContentsMargins(0, 0, 0, 0);
    filterHelpLayout->setSpacing(CommonUi::Spacing::Sm);
    filterHelpLayout->addWidget(m_pinnedFilterButton);
    filterHelpLayout->addWidget(m_caseSensitiveCheck);
    filterHelpLayout->addWidget(m_regexCheck);
    filterHelpLayout->addWidget(shortcutHelp);
    filterHelpLayout->addStretch(1);
    if (auto *viewLayout = qobject_cast<QVBoxLayout *>(m_masterDetail->layout())) {
        viewLayout->insertWidget(viewLayout->indexOf(m_masterDetail->splitter()), filterHelpRow);
    }
}

void ClipHistBrowser::setupTimers() {
    // Paste-and-quit runs after the picker hides so the compositor can refocus
    // the previous window: while the picker's surface still has focus, an
    // injected Ctrl+V lands in the hidden window and the paste is silently lost.
    // The timer is cancellable so a new invocation aborts the pending exit.
    m_pasteTimer = new QTimer(this);
    m_pasteTimer->setSingleShot(true);
    connect(m_pasteTimer, &QTimer::timeout, this, &ClipHistBrowser::pasteAndExit);

    const int timeoutMs = idleTimeoutMs();
    if (timeoutMs > 0) {
        m_idleTimer = new QTimer(this);
        m_idleTimer->setInterval(std::clamp(timeoutMs / 4, 25, 1000));
        connect(m_idleTimer, &QTimer::timeout, this, [this, timeoutMs] {
            if (isVisible() && isActiveWindow()) {
                m_idleClock.restart();
                return;
            }
            if (m_idleClock.elapsed() < timeoutMs) {
                return;
            }
            m_idleTimer->stop();
            emit idleTimeout();
            if (qEnvironmentVariableIsEmpty("CLIPHIST_GUI_KEEP_OPEN_ON_IDLE")) {
                QApplication::quit();
            }
        });
        m_idleClock.start();
        m_idleTimer->start();
    }
}

void ClipHistBrowser::setupShortcuts() {
    auto *shortcuts = new CommonUi::ShortcutMap(this);
    shortcuts->add(kShortcutFocusSearch,
                   [this]() {
                       m_search->setFocus();
                       m_search->selectAll();
                   },
                   QStringLiteral("Focus search"));
    CommonUi::EscapeHandler::install(this, {.onSingleEscape =
                                                [this]() {
                                                    if (m_search && !m_search->text().isEmpty()) {
                                                        m_search->clear();
                                                        return true;
                                                    }
                                                    return false;
                                                },
                                            .onDoubleEscape = []() { QApplication::quit(); },
                                            .doubleEscapeTimeoutMs = 600});
    shortcuts->add(QKeySequence("Ctrl+Q"), []() { QApplication::quit(); },
                   QStringLiteral("Quit"));
    shortcuts->add(kShortcutPinnedFilter, m_pinnedFilterButton,
                   QStringLiteral("Show only pinned items"));
    shortcuts->add(kShortcutCaseSensitive, m_caseSensitiveCheck,
                   QStringLiteral("Case sensitive search"));
    shortcuts->add(kShortcutRegexSearch, m_regexCheck,
                   QStringLiteral("Regex search"));
    shortcuts->add(kShortcutTogglePinned, [this]() { toggleCurrentPinned(); },
                   QStringLiteral("Pin / unpin the selected item"));
    shortcuts->add(kShortcutReload, [this]() { reload(); }, QStringLiteral("Reload history"));
    shortcuts->add(QKeySequence("F5"), [this]() { reload(); }, QStringLiteral("Reload history"));
    shortcuts->add(kShortcutHelp,
                   [this, shortcuts]() {
                       shortcuts->showHelpDialog(this, QStringLiteral("ClipHist Shortcuts"));
                   },
                   QStringLiteral("Keyboard shortcuts"));
    shortcuts->add(QKeySequence("Ctrl+,"),
                   [this]() { openUiSettings(); },
                   QStringLiteral("UI settings"));
}

void ClipHistBrowser::setupList() {
    m_listView = m_masterDetail->listView();
    m_listView->setIconSize(QSize(CommonUi::DesignTokens::List::ThumbnailWidth,
                                  CommonUi::DesignTokens::List::ThumbnailHeight));
    m_listView->setUniformItemSizes(false);
    m_listView->setLayoutMode(QListView::SinglePass);
    m_listView->installEventFilter(this);
    m_listView->viewport()->installEventFilter(this);
    auto *deleteShortcut = new QShortcut(QKeySequence::Delete, m_listView);
    deleteShortcut->setContext(Qt::WidgetShortcut);
    connect(deleteShortcut, &QShortcut::activated, this, &ClipHistBrowser::deleteCurrentEntry);
    auto *listScrollBar = m_listView->verticalScrollBar();
    listScrollBar->installEventFilter(this);

    m_model = new ClipListModel(this, this);
    m_masterDetail->setModel(m_model);
    m_itemDelegate = new ClipItemDelegate(this);
    m_listView->setItemDelegate(m_itemDelegate);
    m_highlighter = new CommonUi::SearchHighlighter(this);
    m_highlighter->attachView(m_listView);
    m_itemDelegate->setSearchHighlighter(m_highlighter);
    connect(m_model, &ClipListModel::highlightTermsChanged, this, [this]() {
        m_highlighter->setHighlightSet(m_model->highlightSet());
    });
    connect(m_itemDelegate, &CommonUi::StandardListItemDelegate::actionClicked, this,
            [this](const QModelIndex &index, int actionId) {
                if (actionId == ClipItemDelegate::AdjustColorAction) {
                    const QColor color = index.data(ClipListModel::ColorRole).value<QColor>();
                    if (!color.isValid()) {
                        return;
                    }
                    m_listView->setCurrentIndex(index);
                    const QColor chosen = CommonUi::ColorPicker::pick(
                        color, this, {.title = tr("Adjust colour"), .showAlpha = true});
                    if (!chosen.isValid()) {
                        return;
                    }
                    const QString hex = CommonUi::ColorUtils::toHexString(chosen);
                    CommonUi::Clipboard::copyText(
                        hex, QString::fromLatin1(CommonUi::Clipboard::kTextPlainUtf8),
                        CommonUi::Clipboard::CopyMode::Synchronous);
                    m_previewTitle->setText(QStringLiteral("Copied %1").arg(hex));
                    CommonUi::setTextStyle(
                        m_previewTitle,
                        {CommonUi::ColorRole::SuccessText, CommonUi::FontScale::Base, true});
                    return;
                }
                if (actionId != ClipItemDelegate::DownloadSongAction) {
                    return;
                }
                m_listView->setCurrentIndex(index);
                downloadSong(index);
            });

    // The master/detail view owns the search debounce, so it flushes the filter
    // in the activation handler below rather than letting the controller do it.
    auto *searchController = m_masterDetail->installController({
        .searchNavigationMovesSelection = true,
        .focusListOnSearchNavigation = false,
        .listUpToSearch = false,
        .flushSearchBeforeActivate = false,
        .typeToSearch = false,
        .tabFromSearchToList = false,
        .tabFromListToSearch = false,
        .extendSelectionWithShift = false,
    });
    connect(searchController, &CommonUi::SearchListController::activated, this,
            [this](const QModelIndex &index) {
                m_masterDetail->flushFilter();
                selectCurrent(index);
            });
    connect(m_listView->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            &ClipHistBrowser::onCurrentRowChanged);
    connect(m_listView, &QListView::activated, this, &ClipHistBrowser::selectCurrent);
}

void ClipHistBrowser::setPreviewTitleTone(bool error) {
    CommonUi::setTextStyle(m_previewTitle,
                           error ? CommonUi::TextStyle{CommonUi::ColorRole::Error,
                                                       CommonUi::FontScale::Base, true}
                                 : CommonUi::TextStyles::SectionWide);
}

void ClipHistBrowser::setupPreviewPane() {
    auto *rightContainer = new QWidget(this);
    auto *rightLayout = new QVBoxLayout(rightContainer);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space6));

    auto *previewHeader = new QHBoxLayout();
    previewHeader->setContentsMargins(0, 0, 0, 0);
    previewHeader->setSpacing(CommonUi::scalePx(CommonUi::DesignTokens::Spacing::Space6));
    m_previewTitle = new QLabel("Preview", rightContainer);
    m_previewTitle->setObjectName("previewTitle");
    m_previewTitle->setTextFormat(Qt::RichText);
    // The header sits in a layout that already spaces it out, so the title only
    // needs the small inset the old `padding: 2px 4px` gave it.
    m_previewTitle->setContentsMargins(CommonUi::scalePx(4), CommonUi::scalePx(2),
                                       CommonUi::scalePx(4), CommonUi::scalePx(2));
    setPreviewTitleTone(false);
    previewHeader->addWidget(m_previewTitle, 1);

    // Byte size of the previewed entry, right of the title in quiet grey text
    // so it never competes with the preview itself.
    m_previewStats = new QLabel(rightContainer);
    m_previewStats->setObjectName("previewStats");
    CommonUi::setTextStyle(m_previewStats,
                           {CommonUi::ColorRole::DimText, CommonUi::FontScale::Xs});
    m_previewStats->setContentsMargins(CommonUi::Spacing::Xs, CommonUi::Spacing::Xxs,
                                       CommonUi::Spacing::Xs, CommonUi::Spacing::Xxs);
    previewHeader->addWidget(m_previewStats);

    m_copyButton = new CommonUi::SmallButton("Copy", rightContainer);
    m_copyButton->setObjectName("copyButton");
    m_copyButton->setEnabled(false);
    m_copyButton->setCursor(Qt::PointingHandCursor);
    m_copyButton->setToolTip("Copy full content to clipboard");
    m_copyButton->installEventFilter(this);
    connect(m_copyButton, &QPushButton::clicked, this, &ClipHistBrowser::copyCurrentEntryFull);
    previewHeader->addWidget(m_copyButton);

    m_pinButton = new CommonUi::SmallButton("Pin", rightContainer);
    m_pinButton->setObjectName("pinButton");
    m_pinButton->setCheckable(true);
    m_pinButton->setEnabled(false);
    m_pinButton->setCursor(Qt::PointingHandCursor);
    m_pinButton->setToolTip(QStringLiteral("Pin / unpin this item (%1)")
                                .arg(CommonUi::ShortcutMap::keyLabel(kShortcutTogglePinned)));
    m_pinButton->installEventFilter(this);
    connect(m_pinButton, &QPushButton::clicked, this, &ClipHistBrowser::toggleCurrentPinned);
    previewHeader->addWidget(m_pinButton);

    m_deleteButton = new CommonUi::ConfirmButton(
        "Delete", "Confirm", CommonUi::DesignTokens::Motion::DurationConfirmRevertMs,
        rightContainer);
    m_deleteButton->setObjectName("deleteButton");
    CommonUi::setStyleVariant(m_deleteButton, CommonUi::StyleVariant::Danger);

    m_deleteButton->setEnabled(false);
    m_deleteButton->setCursor(Qt::PointingHandCursor);
    m_deleteButton->setToolTip("Delete this item from clipboard history (Delete)");
    m_deleteButton->installEventFilter(this);
    connect(m_deleteButton, &CommonUi::ConfirmButton::confirmed, this,
            &ClipHistBrowser::deleteCurrentEntry);
    previewHeader->addWidget(m_deleteButton);
    rightLayout->addLayout(previewHeader);

    m_previewPane = new CommonUi::FilePreviewPane(rightContainer);
    m_previewPane->setObjectName(QStringLiteral("clipboardEntryPreviewPane"));
    m_previewPane->setHeaderVisible(false);
    m_previewPane->setPlaceholderText(QString());
    m_previewPane->textView()->setReadOnly(false);
    m_previewPane->textView()->installEventFilter(this);
    connect(m_previewPane->textView(), &QPlainTextEdit::textChanged, this, [this]() {
        if (!m_settingPreviewText) {
            m_previewEdited = true;
        }
    });

    m_previewSplitter = new CommonUi::GripSplitter(Qt::Vertical, rightContainer);
    m_previewSplitter->setObjectName(QStringLiteral("entryPreviewSplitter"));
    m_previewSplitter->addWidget(m_previewPane);

    m_fileContentsPreviewPane = new CommonUi::FilePreviewPane(m_previewSplitter);
    m_fileContentsPreviewPane->setObjectName(QStringLiteral("fileContentsPreviewPane"));
    m_fileContentsPreviewPane->setLineNumbersVisible(false);
    m_previewSplitter->addWidget(m_fileContentsPreviewPane);
    m_fileContentsPreviewPane->hide();
    m_previewSplitter->setStretchFactor(0, 0);
    m_previewSplitter->setStretchFactor(1, 1);
    m_previewSplitter->setSizes({160, 540});
    rightLayout->addWidget(m_previewSplitter, 1);

    m_masterDetail->setDetailWidget(rightContainer);
    m_masterDetail->setInitialSplitterSizes({600, 400});
    m_masterDetail->enableStatePersistence(QStringLiteral("cliphist-gui"), QStringLiteral("main"));
}

void ClipHistBrowser::setupTabOrder() {
    setTabOrder(m_search, m_pinnedFilterButton);
    setTabOrder(m_pinnedFilterButton, m_caseSensitiveCheck);
    setTabOrder(m_caseSensitiveCheck, m_regexCheck);
    setTabOrder(m_regexCheck, m_listView);
    setTabOrder(m_listView, m_copyButton);
    setTabOrder(m_copyButton, m_pinButton);
    setTabOrder(m_pinButton, m_deleteButton);
}
