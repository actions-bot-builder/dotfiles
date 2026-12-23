#pragma once

#include "config.h"
#include "model.h"
#include <common-qt/lazy_file_tree_widget.h>
#include <common-qt/process_runner.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/status_controller.h>

#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QUndoStack>
#include <QWidget>

// Yek Prompt main window and path row delegate.

class QVBoxLayout;

namespace CommonUi {
class ExtendedSelection;
}

#include <common-qt/path_completer.h>
class PresetCommand;

class PathItemDelegate : public CommonUi::StandardListItemDelegate {
    Q_OBJECT
public:
    explicit PathItemDelegate(QObject *parent = nullptr);

    CommonUi::StandardListItemOptions
    extractOptions(const QStyleOptionViewItem &option,
                   const QModelIndex &index) const override;
};

class MainWindow : public QWidget {
    Q_OBJECT
public:
    friend class PresetCommand;

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void addPaths(const QStringList &rawPaths);
    void removeSelected();
    void copySelectedPaths();
    void runYekAndCopy();
    void selectPreset(const QString &presetName);
    void savePreset();
    void saveAsPreset();
    void overridePreset(const QString &presetName);
    void saveCurrentAsPreset() { saveAsPreset(); }
    void deletePreset();

    QString currentPresetName() const { return m_currentPresetName; }
    void setCurrentPreset(const QString &presetName);
    void highlightPreset(const QString &presetName);
    void selectPresetPaths(const QStringList &paths);
    void applyPresetPaths(const QString &name, const QStringList &paths);
    void insertPresetDirect(int index, const QString &name, const QStringList &paths);
    void removePresetDirect(const QString &name);
    QStringList pathsToSave() const;

    void undo();
    void redo();

    void setActiveTreeRoot(const QString &path);

    // Groups: collapse the selected paths into one expandable row.
    void groupSelected();
    void ungroupGroup(const QString &groupId);

public slots:
    void activateExisting();

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    void onSelectionChanged();
    void onPathDoubleClicked(const QModelIndex &index);
    void onExplorerPathChecked(const QString &path, bool checked);
    void showTreeContextMenu(const QString &path, const QPoint &globalPos);
    void onPresetDoubleClicked(QListWidgetItem *item);
    void onYekFinished(const CommonUi::ProcessResult &result);
    void copyGeneratedCommand();
    void showPathListContextMenu(const QPoint &pos);
    void runTokenYek();
    void onTokenCountUpdated(int tokens);
    void onTokenCountError(const QString &error);

private:
    void setupUi();
    /// setupUi() in the order the window is assembled, so a change to one area
    /// of it touches one function.
    void setupTopBar(QVBoxLayout *rootLayout);
    void setupLeftPane(QSplitter *splitter);
    void setupCenterPane(QSplitter *splitter);
    void setupRightPane(QSplitter *splitter);
    void setupStatusBar(QVBoxLayout *rootLayout);
    void setupShortcuts();
    void populatePresetsList();
    void updateRightPaneSizes();
    void updateTreePreview();
    void updateGeneratedCommand();
    void rebuildExplorerTree();
    void applyExplorerStyles();
    void updateIgnorePatterns();
    void syncKnownPaths();
    void setOutputPaneExpanded(bool expanded);
    void updateStatusBar();
    void setStatus(const QString &text, bool isError);
    void scheduleTokenCount();
    void cancelTokenCounting();
    void runTokenCounter(const QString &text, quint64 generation);
    void runTokenCounterProcess(const QString &text, quint64 generation,
                                const QString &script, bool viaUv);
    void openFilePicker();
    void openFolderPicker();
    void pasteFromClipboard();
    void copyToClipboard(const QString &text);
    void setGroupExpanded(const QString &groupId, bool expanded);
    void toggleGroupExpanded(const QString &groupId);
    void syncGroupsToConfig();

    void handlePathEditEnter();
    void pushUndoCommand(const QStringList &oldPaths, const QList<PathGroup> &oldGroups,
                         const QStringList &newPaths, const QList<PathGroup> &newGroups,
                         const QString &text);
    void restorePathState(const QStringList &paths, const QList<PathGroup> &groups);
    QStringList currentPaths() const;

    QString buildGeneratedCommand() const;

    AppConfig m_config;
    PathListModel *m_model = nullptr;
    QListView *m_listView = nullptr;
    CommonUi::ExtendedSelection *m_extendedSelection = nullptr;
    PathCompleter *m_pathCompleter = nullptr;
    QUndoStack *m_undoStack = nullptr;

    // Explorer tree
    CommonUi::LazyFileTreeWidget *m_explorerTree = nullptr;
    QLabel *m_treeRootLabel = nullptr;
    QPlainTextEdit *m_ignorePatternsEdit = nullptr;

    // Presets & previews
    QSplitter *m_mainSplitter = nullptr;
    QSplitter *m_rightSplitter = nullptr;
    QListWidget *m_presetsList = nullptr;
    QPushButton *m_savePresetBtn = nullptr;
    QPushButton *m_saveAsPresetBtn = nullptr;
    QPlainTextEdit *m_treePreviewEdit = nullptr;
    QLineEdit *m_customYekArgsEdit = nullptr;
    QPushButton *m_outputToggleButton = nullptr;
    QPlainTextEdit *m_outputPreviewEdit = nullptr;

    // Filter, manual add, undo/redo & command preview
    QLineEdit *m_filterEdit = nullptr;
    QPushButton *m_undoBtn = nullptr;
    QPushButton *m_redoBtn = nullptr;
    QLineEdit *m_manualPathEdit = nullptr;
    QLineEdit *m_commandPreviewEdit = nullptr;
    QPushButton *m_copyCommandBtn = nullptr;

    // Top & bottom status
    QPushButton *m_runYekBtn = nullptr;
    QLabel *m_statusMessageLabel = nullptr;
    CommonUi::StatusController *m_statusController = nullptr;
    QLabel *m_tokenLabel = nullptr;
    QLabel *m_selectionStatsLabel = nullptr;

    // Token counting
    QTimer *m_tokenDebounceTimer = nullptr;
    quint64 m_tokenRunGeneration = 0;

    // Async process
    QStringList m_lastRunTargetPaths;
    QStringList m_lastRunIgnorePatterns;

    // State
    QSet<QString> m_selectedPaths;
    QSet<QString> m_excludedPaths;
    QString m_activeTreeRoot;
    QString m_currentPresetName;
    int m_lastClickedRow = -1;
    bool m_isRunning = false;
};
