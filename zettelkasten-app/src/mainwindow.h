#pragma once

#include <QHash>
#include <QSet>
#include <QVector>
#include <QWidget>

class QTextDocument;
class QUndoStack;

class QCheckBox;
class QCloseEvent;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTimer;
namespace CommonUi {
class TagChipEditor;
class UndoController;
} // namespace CommonUi

namespace DotfilesQt {
class UpdateNotice;
}

struct Note {
    QString id;
    QString body;
    QStringList tags;
};

class MainWindow : public QWidget {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    /// Note lifecycle history (create/save of drafts). Editing inside a note is
    /// undone by that note's own QTextDocument, not by this stack; Git commit,
    /// pull and push stay outside undo entirely.
    QUndoStack *noteHistory() const;

public slots:
    void activateExisting();

signals:
    /// The background git half of a save settled (successfully or not).
    void saveFinished();

protected:
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private slots:
    void refreshNotes();
    void filterNotes();
    void selectCurrentNote();
    void createNote();
    void saveNote();
    void pullNotes();

private:
    friend class NewNoteCommand;

    void setupUi();
    QString createTimestampId() const;
    Note noteForId(const QString &id) const;
    Note currentEditorNote() const;
    void captureCurrentNote();
    void updateModifiedIndicator(const QString &id);
    void rebuildList();
    void loadNote(const QString &id);
    void showNote(const Note &note);
    void startDraft();

    /// One QTextDocument per note, so switching notes keeps each note's native
    /// undo history instead of resetting the single editor document.
    QTextDocument *documentForId(const QString &id);
    void applyDocumentToEditor(const QString &id);
    void replaceDocumentContent(QTextDocument *document, const QString &body);
    void removeDocument(const QString &id);
    void pruneDocuments();

    /// Draft transitions driven by NewNoteCommand: redo opens the draft again,
    /// undo removes it and returns to the note it was started from.
    void openDraft(const QString &previousId, const QString &draftId);
    void closeDraft(const QString &previousId, const QString &draftId);
    void selectRowForId(const QString &id);
    /// Writes the notes locally (fast, kept synchronous) and hands the git
    /// synchronization to a worker thread; returns false only when the local
    /// write failed, which is what closeEvent() has to decide on.
    bool savePendingNotes(const QStringList &ids);
    /// Result of the background part of a save.
    struct SyncOutcome {
        QStringList changedIds;
        QStringList failures;
    };
    void syncSavedNotes(const QStringList &relativePaths);
    void finishSave(int writtenCount, const SyncOutcome &outcome);
    bool pullRemoteChanges(QStringList *changedIds, QString *error = nullptr) const;
    void applyPulledChanges(const QStringList &changedIds);
    void notifyGitFailure(const QString &message) const;
    QString notePath(const QString &id) const;

    QString m_repositoryPath;
    bool m_pullInFlight = false;
    /// A save's pull/add/commit/push is running on a worker. Another save waits
    /// in m_pendingSyncPaths instead of racing git on the index lock.
    bool m_saveInFlight = false;
    QStringList m_pendingSyncPaths;
    /// closeEvent() asked to save first: close again once the worker reports.
    bool m_closeAfterSave = false;
    QVector<Note> m_notes;
    QHash<QString, Note> m_workingNotes;
    QSet<QString> m_draftIds;
    QString m_currentId;
    bool m_loadingNote = false;

    QHash<QString, QTextDocument *> m_documents;
    CommonUi::UndoController *m_undoController = nullptr;
    DotfilesQt::UpdateNotice *m_updateNotice = nullptr;
    QUndoStack *m_noteStack = nullptr;

    QLineEdit *m_search = nullptr;
    QCheckBox *m_tagsOnly = nullptr;
    QListWidget *m_noteList = nullptr;
    QLabel *m_noteHeading = nullptr;
    QPlainTextEdit *m_editor = nullptr;
    CommonUi::TagChipEditor *m_tags = nullptr;
    QLabel *m_status = nullptr;
    QPushButton *m_pullButton = nullptr;
    QPushButton *m_saveButton = nullptr;
};
