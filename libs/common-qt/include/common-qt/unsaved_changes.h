#pragma once

#include <QString>

class QWidget;

namespace CommonUi {

/// What the user chose when asked about unsaved edits.
enum class UnsavedChangesChoice { Save, Discard, Cancel };

/// Modal "unsaved changes" prompt, shown before a window, tab or document is
/// closed with edits that only live in memory.
///
/// `description` names what would be lost ("\"notes.md\" has unsaved changes.").
/// The caller acts on the result: Save writes them and continues only when the
/// write succeeded, Discard continues, Cancel aborts the close.
UnsavedChangesChoice
promptUnsavedChanges(QWidget *parent, const QString &description,
                     const QString &saveLabel = QStringLiteral("Save changes"));

/// Modal confirmation for one action that loses or changes what is on disk
/// (reloading over unsaved edits, saving in another encoding, recreating a file
/// deleted underneath the editor). Returns true only when the user confirmed.
/// `confirmLabel` names the action; Cancel is always the escape route.
bool confirmDestructiveAction(QWidget *parent, const QString &title, const QString &description,
                              const QString &confirmLabel,
                              const QString &informativeText = QString());

}