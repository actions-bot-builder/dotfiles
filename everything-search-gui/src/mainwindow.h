#pragma once

#include "searchcontroller.h"

#include <QByteArray>
#include <QMainWindow>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTableView>
#include <Qt>

// Everything Search main window.

class QCheckBox;
class QComboBox;
class QFrame;
class QTimer;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QVBoxLayout;

namespace CommonUi {
class FilePreviewPane;
class IssueLog;
class PersistedSplitter;
class SearchBar;
class SearchHighlighter;
}

class SearchDelegate;
class SearchModel;
struct SearchResultItem;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

public slots:
    void activateExisting();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool event(QEvent *event) override;

private slots:
    void triggerSearch();
    void onSelectionChanged();
    void openSelected();
    void openSelectedWith();
    void openSelectedContainingFolder();
    void openSelectedTerminal();
    void copySelectedPaths();
    void copySelectedShellPaths();
    void trashSelected();
    void openSettings();
    void showQueryHistory();
    void reindexHdd();

private:
    void setupUi();
    /// setupUi() in the order the window is assembled, so a change to one area
    /// of it touches one function.
    void setupSearchRow(QVBoxLayout *rootLayout);
    void setupOptionsRow(QVBoxLayout *rootLayout);
    void setupResultsSplitter(QVBoxLayout *rootLayout);
    void setupWarningNotice(QVBoxLayout *rootLayout);
    void setupStatusBar(QVBoxLayout *rootLayout);
    void setupBindings();
    void setupShortcuts();
    void updateIssueIndicator();
    void showIssuesDialog();
    void openItem(const SearchResultItem &item);
    void rememberQuery(const QString &query);
    void checkSystemWarnings();
    void handleResultsAboutToApply(const SearchBatch &batch);
    void handleSearchResults(const SearchBatch &batch);
    void handleRebuildFinished(bool ok, const QString &error, qulonglong indexed);

    CommonUi::SearchBar *m_searchEdit = nullptr;
    CommonUi::SearchHighlighter *m_highlighter = nullptr;
    QTimer *m_historyTimer = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QFrame *m_warningNotice = nullptr;
    QLabel *m_warningBar = nullptr;

    QCheckBox *m_fuzzyCheck = nullptr;
    QCheckBox *m_caseCheck = nullptr;
    QCheckBox *m_foldersOnlyCheck = nullptr;
    QComboBox *m_backendCombo = nullptr;
    QLineEdit *m_limitEdit = nullptr;

    QPushButton *m_reindexHddBtn = nullptr;
    QPushButton *m_settingsBtn = nullptr;

    CommonUi::PersistedSplitter *m_splitter = nullptr;
    QTableView *m_tableView = nullptr;
    SearchModel *m_model = nullptr;
    SearchDelegate *m_delegate = nullptr;
    SearchController *m_searchController = nullptr;
    int m_sortColumn = -1;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    CommonUi::FilePreviewPane *m_previewPane = nullptr;

    QLabel *m_statusLabel = nullptr;
    QToolButton *m_issueButton = nullptr;
    CommonUi::IssueLog *m_issueLog = nullptr;

    // View selection state carried across the controller's model reset.
    QSet<QByteArray> m_selectedPathsBeforeReset;
    QByteArray m_currentPathBeforeReset;
    bool m_restoreSelectionAfterReset = false;
    bool m_applyingResults = false;
    bool m_userMovedSelection = false;
    bool m_preserveSelectionAfterRebuild = false;
    QString m_statusBeforeRebuild;
};
