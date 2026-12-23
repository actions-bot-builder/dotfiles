#pragma once

#include <QCompleter>
#include <QString>
#include <QStringList>

class QLineEdit;
class QStringListModel;

namespace CommonUi {

/// Absolute paths `text` can complete to, including hidden entries.
///
/// `~` is expanded; directories keep a trailing separator so confirming one
/// continues completing inside it.
QStringList pathCompletionCandidates(const QString &text);

/// Path completer that reads the filesystem synchronously.
class PathCompleter : public QCompleter {
    Q_OBJECT
public:
    explicit PathCompleter(QObject *parent = nullptr);
    ~PathCompleter() override;

    /// Re-reads the directory `text` points into and refreshes the popup.
    void refreshForText(const QString &text);

    /// Hooks `edit` up to this completer: typing refreshes the popup, Tab
    /// completes, accepting a directory offers its contents. Tab is consumed
    /// only when something completed, so it still moves focus otherwise.
    /// One completer drives one edit.
    bool attachTo(QLineEdit *edit);

    /// Autocompletes the text in `edit`; returns whether it changed, i.e.
    /// whether Tab should be consumed.
    bool autocomplete(QLineEdit *edit);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    QStringList splitPath(const QString &path) const override;
    QString pathFromIndex(const QModelIndex &index) const override;

private:
    QStringListModel *m_model = nullptr;
    QLineEdit *m_edit = nullptr;
    bool m_usesHomeShorthand = false;
};

}
using CommonUi::PathCompleter;
using CommonUi::pathCompletionCandidates;
