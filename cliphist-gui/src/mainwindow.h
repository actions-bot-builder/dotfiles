#pragma once

#include "clip_thumbnail_provider.h"
#include "clipentry.h"
#include <common-qt/confirm_button.h>
#include <common-qt/job_queue.h>
#include <common-qt/lru_cache.h>
#include <common-qt/standard_list_item_delegate.h>
#include <QElapsedTimer>
#include <QHash>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QPixmap>
#include <common-qt/file_preview_pane.h>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUndoStack>
#include <QWidget>

// Clipboard history browser window and item delegate.

class ClipHistBrowser;
class ClipListModel;
class PinEntryCommand;

namespace CommonUi {
class ConfirmButton;
class GripSplitter;
class MasterDetailView;
class UndoController;
} // namespace CommonUi

class ClipItemDelegate : public CommonUi::StandardListItemDelegate {
    Q_OBJECT
public:
    enum Action { DownloadSongAction = 0, AdjustColorAction };

    explicit ClipItemDelegate(QObject *parent = nullptr);

    /// Hit/test rectangle of the download button, shared by paint() and the
    /// browser's click handling.
    static QRect downloadButtonRect(const QRect &itemRect);
    /// Rectangle of the download glyph, centred inside the button.
    static QRect downloadIconRect(const QRect &itemRect);
    /// Rectangle of the colour swatch the base delegate paints, shared by the
    /// painted swatch and the click target that opens the adjustment popover.
    static QRect colorSwatchRect(const QRect &itemRect);

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override;
    QVector<CommonUi::CardAction> actionAreas(const QStyleOptionViewItem &option,
                                              const QModelIndex &index) const override;

private:
    CommonUi::StandardListItemOptions
    extractOptions(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

/// Streams `cliphist list` and parses it into batches, keeping the GUI
/// responsive on huge histories.
struct ClipLoadEvent {
    QList<ClipEntry> batch;
    QString error;
};
struct ClipLoadRequest {};
using ClipLoadQueue = CommonUi::JobQueue<ClipLoadRequest, ClipLoadEvent>;

class ClipHistBrowser : public QWidget, public IClipDecoder {
    Q_OBJECT
public:
    explicit ClipHistBrowser(QWidget *parent = nullptr);
    ~ClipHistBrowser() override;

    QPixmap thumbnail(const QString &entryId) const override;
    QPixmap placeholderIcon() const override { return m_placeholderIcon; }
    void requestDecode(const ClipEntry &entry) override;

    /// Persists the pin, then updates the model. Returns false and leaves the
    /// application state untouched when the write or the removal fails.
    bool pinEntry(const ClipEntry &entry);
    bool unpinEntry(const QString &entryId);
    bool isPinned(const QString &entryId) const;
    /// Pin/unpin history. The "Pinned only" filter is view state and is not
    /// part of it.
    QUndoStack *undoStack() { return &m_undoStack; }
    QString pinDir() const;
    void setPinDirectory(const QString &dir);
    void loadPinsFromDisk();

public slots:
    void activateExisting();
    void reload(bool preserveSelection = false);
    void toggleCurrentPinned();
    void deleteCurrentEntry();
    void onPinnedFilterToggled(bool checked);
    void onCaseSensitiveToggled(bool checked);
    void onRegexSearchToggled(bool checked);

signals:
    /// Emitted instead of quitting when the picker has been unfocused for
    /// CLIPHIST_GUI_IDLE_TIMEOUT_MS. Tests keep the process alive with
    /// CLIPHIST_GUI_KEEP_OPEN_ON_IDLE and observe this signal.
    void idleTimeout();
    /// One asynchronous `cliphist delete` settled; the model is updated first
    /// when `ok` is true. Observable so a caller need not poll the row count.
    void deleteFinished(const QString &entryId, bool ok);

protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void changeEvent(QEvent *event) override;

private slots:
    void openUiSettings();
    void onBatchLoaded(const QList<ClipEntry> &batch);
    void onLoadingFinished();
    void onLoaderError(const QString &error);
    void applyFilter();
    void onCurrentRowChanged(const QModelIndex &current, const QModelIndex &previous);
    void onImageDecoded(const QString &entryId, const QImage &thumb, const QImage &preview);
    void onTextDecoded(const QString &entryId, const QString &text);
    void onDecodeFailed(const QString &entryId);
    void selectCurrent(const QModelIndex &index = QModelIndex());
    void copyCurrentEntryFull();
    void pasteAndExit();
    /// Paste state machine steps: wait for focus, then inject with one retry per
    /// tool. Each step is a timer subprocess callback, never a sleep loop.
    void pasteWhenFocused();
    void runNextInjector();
    void finishPaste();
    void doCopy(const QModelIndex &index, bool pasteAndExit);
    void openFullscreenPreviewForCurrent();

private:
    friend class PinEntryCommand;
    void setupUi();
    void setupSearchBar();
    void setupTimers();
    void setupShortcuts();
    void setupList();
    void setupPreviewPane();
    void setupTabOrder();
    void selectFirst();
    void appendDeferredPage(int limit);
    void requestMoreEntries();
    void maybeLoadMoreFromScroll();
    /// Single persistence path for pin and unpin: writes atomically, reports
    /// the failure to the user and only then touches the in-memory state.
    bool setPinnedPersisted(const ClipEntry &entry, bool pinned);
    void reportPinFailure(const QString &action, const QString &detail);
    /// Removes the history row asynchronously, then drops the pinned copy and
    /// the caches in finishDelete().
    void deleteHistoryEntry(const QString &entryId, int deletedRow);
    void finishDelete(const QString &entryId, int deletedRow);
    void reportDeleteFailure(const QString &detail);
    void showImage(const QPixmap &pixmap);
    void showText(const QString &text);
    void fitTextPreviewToContents();
    void updatePinButtonState();
    /// Byte size of the current entry, beside the preview title.
    void updatePreviewStats();
    /// The preview header's tone: the accent heading it normally shows, or the
    /// error one for a failed load or copy. Both are the same emphasised body
    /// text, so only the ink changes.
    void setPreviewTitleTone(bool error);
    void downloadSong(const QModelIndex &index);
    QString pinFilePath(const QString &entryId) const;
    static QString queryHistoryPath();
    QStringList loadQueryHistory() const;
    void rememberQuery(const QString &query);

    QLineEdit *m_search = nullptr;
    QTimer *m_historyTimer = nullptr;
    QCheckBox *m_pinnedFilterButton = nullptr;
    QCheckBox *m_caseSensitiveCheck = nullptr;
    QCheckBox *m_regexCheck = nullptr;
    QListView *m_listView = nullptr;
    ClipItemDelegate *m_itemDelegate = nullptr;
    CommonUi::SearchHighlighter *m_highlighter = nullptr;
    QLabel *m_previewTitle = nullptr;
    QLabel *m_previewStats = nullptr;
    QPushButton *m_copyButton = nullptr;
    QPushButton *m_pinButton = nullptr;
    CommonUi::ConfirmButton *m_deleteButton = nullptr;
    CommonUi::FilePreviewPane *m_previewPane = nullptr;
    CommonUi::FilePreviewPane *m_fileContentsPreviewPane = nullptr;
    CommonUi::GripSplitter *m_previewSplitter = nullptr;
    CommonUi::MasterDetailView *m_masterDetail = nullptr;
    QTimer *m_pasteTimer = nullptr;
    QTimer *m_idleTimer = nullptr;
    QElapsedTimer m_idleClock;
    ClipListModel *m_model = nullptr;
    ClipLoadQueue *m_loader = nullptr;
    QString m_cacheDir;
    QString m_pinDir;
    QString m_customPinDir;
    QSet<QString> m_pinnedIds;
    QPixmap m_placeholderIcon;

    // Bounded so a long clipboard session cannot grow memory without limit:
    // thumbnails are ~20 KB, previews ~4 MB and decoded text is capped per
    // entry by cliphist's preview width.
    mutable CommonUi::LruCache<QString, QPixmap> m_thumbnailCache{400};
    mutable CommonUi::LruCache<QString, QPixmap> m_imageCache{8};
    mutable CommonUi::LruCache<QString, QString> m_textCache{200};
    /// Decoded payload byte size of binary entries, for the preview stats.
    CommonUi::LruCache<QString, qint64> m_binarySizeCache{400};
    QSet<QString> m_loadingIds;
    /// Entry whose decode should open the fullscreen viewer as soon as it
    /// finishes; Space pressed before the asynchronous decode completed.
    QString m_pendingFullscreenEntryId;
    QString m_lastError;
    QList<ClipEntry> m_deferredEntries;
    int m_deferredOffset = 0;
    int m_loadedHistoryCount = 0;
    bool m_moreEntriesRequested = false;
    bool m_loadingFinished = false;
    bool m_previewEdited = false;
    bool m_settingPreviewText = false;
    bool m_pastePending = false;
    QElapsedTimer m_pasteFocusClock;
    int m_pasteInjectorIndex = 0;
    int m_pasteInjectorAttempt = 0;
    bool m_pasteToFoot = false;
    bool m_pasteToVSCode = false;
    QString m_pasteError;
    QSet<QString> m_loadedIds;
    QString m_restoreEntryId;
    bool m_initialLoadDone = false;
    CommonUi::UndoController *m_undoController = nullptr;
    QUndoStack m_undoStack;
};
