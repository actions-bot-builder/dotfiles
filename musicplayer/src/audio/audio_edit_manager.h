#pragma once
#include <QObject>
#include <QString>
#include <QHash>
#include <QUndoStack>
#include <QStringList>

// State manager for pending audio tag edits.

class AudioEditManager : public QObject {
    Q_OBJECT
public:
    static AudioEditManager* instance();

    QUndoStack* undoStack() { return &m_undoStack; }

    /// Renders the edit on a worker thread; the undo command is pushed once the
    /// render finishes, so the GUI thread never runs ffmpeg.
    void addEdit(const QString& originalFile, const QString& actionName, qint64 startMs, qint64 endMs);
    /// Blocking variant, for a caller that is already off the GUI thread.
    bool applyGain(const QString& filePath, double dbGain);
    /// Runs the gain render on a worker thread and reports through gainApplied().
    void applyGainAsync(const QString& filePath, double dbGain);

    QString getActiveFilePath(const QString& originalFile) const;
    bool hasUnsavedChanges(const QString& originalFile) const;
    bool hasAnyUnsavedChanges() const;

    bool saveChanges(const QString& originalFile);
    void discardChanges(const QString& originalFile);

    QStringList getModifiedFiles() const;
    QStringList getActionsForFile(const QString& originalFile) const;

    /// Pure file work: safe on a worker thread, which is where addEdit() runs it.
    static QString generateTempFile(const QString& originalFile, const QString& inFile, const QString& actionName, qint64 startMs, qint64 endMs);
    void setActiveState(const QString& originalFile, const QString& tempFile, const QStringList& actions);

signals:
    void activeFileChanged(const QString& originalFile, const QString& activeTempFile);
    void unsavedEditsChanged(const QString& originalFile, bool hasUnsaved);
    /// Result of one applyGainAsync() render.
    void gainApplied(const QString& filePath, bool ok);

private:
    AudioEditManager() = default;
    /// File work only: no member state and no signals, so it is safe on a
    /// worker thread. The GUI-thread half is applyGain().
    static bool applyGainToFile(const QString& filePath, double dbGain);
    void finishGain(const QString& filePath);
    static AudioEditManager* s_instance;

    QUndoStack m_undoStack;

    struct EditState {
        QString tempFile;
        QStringList actions;
    };

    QHash<QString, EditState> m_activeStates;
};
