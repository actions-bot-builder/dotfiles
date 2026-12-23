#include "common-qt/path_completer.h"

#include "common-qt/path_utils.h"

#include <common-qt/widgets.h>
#include <QStringListModel>

namespace CommonUi {

namespace {

QString expandHome(const QString &text, bool *usesHomeShorthand = nullptr) {
    const bool shorthand = text.startsWith('~');
    if (usesHomeShorthand) {
        *usesHomeShorthand = shorthand;
    }
    if (!shorthand) {
        return text;
    }
    // The completer keeps expanding only `~`: a `$VAR` the user is still
    // typing has to stay literal so it can be completed name by name.
    return PathUtils::expandHome(text);
}

}
QStringList pathCompletionCandidates(const QString &text) {
    if (text.isEmpty()) {
        return {};
    }

    const QString expanded = expandHome(text);
    const int separator = expanded.lastIndexOf('/');

    QString directory;
    QString namePrefix;
    if (separator < 0) {
        directory = QDir::currentPath();
        namePrefix = expanded;
    } else {
        directory = expanded.left(separator + 1);
        namePrefix = expanded.mid(separator + 1);
    }
    if (directory.isEmpty()) {
        directory = QDir::currentPath();
    }

    const QDir dir(directory);
    if (!dir.exists()) {
        return {};
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
        QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);

    QStringList candidates;
    candidates.reserve(entries.size());
    for (const QFileInfo &entry : entries) {
        const QString name = entry.fileName();
        if (!name.startsWith(namePrefix, Qt::CaseInsensitive)) {
            continue;
        }
        QString path = dir.cleanPath(dir.absoluteFilePath(name));
        if (entry.isDir()) {
            path += '/';
        }
        candidates.append(path);
    }
    return candidates;
}

PathCompleter::PathCompleter(QObject *parent)
    : QCompleter(parent), m_model(new QStringListModel(this)) {
    setModel(m_model);
    setCompletionMode(QCompleter::PopupCompletion);
    setCaseSensitivity(Qt::CaseInsensitive);
    setFilterMode(Qt::MatchStartsWith);
    setWrapAround(false);
    setMaxVisibleItems(12);
}

PathCompleter::~PathCompleter() = default;

void PathCompleter::refreshForText(const QString &text) {
    const QString expanded = expandHome(text, &m_usesHomeShorthand);
    m_model->setStringList(pathCompletionCandidates(text));
    setCompletionPrefix(expanded);
}

bool PathCompleter::attachTo(QLineEdit *edit) {
    if (!edit) {
        return false;
    }

    m_edit = edit;
    edit->setCompleter(this);
    // Filters run newest first, so this one sees Tab before the line edit turns
    // it into focus navigation.
    edit->installEventFilter(this);
    if (QWidget *popup = this->popup()) {
        popup->installEventFilter(this);
    }

    connect(edit, &QLineEdit::textEdited, this, [this](const QString &text) {
        refreshForText(text);
        complete();
    });
    connect(this, QOverload<const QString &>::of(&QCompleter::activated), this,
            [this, edit](const QString &completion) {
                edit->setText(completion);
                refreshForText(completion);
                if (completion.endsWith('/')) {
                    complete();
                }
            });
    return true;
}

bool PathCompleter::eventFilter(QObject *watched, QEvent *event) {
    if (m_edit && event->type() == QEvent::KeyPress) {
        auto *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Tab && keyEvent->modifiers() == Qt::NoModifier) {
            // Consumed only when the path actually completed, so Tab still
            // moves focus out of a field with nothing to offer. Shift+Tab
            // arrives as Backtab and is never touched.
            if (autocomplete(m_edit)) {
                return true;
            }
        }
    }
    return QCompleter::eventFilter(watched, event);
}

bool PathCompleter::autocomplete(QLineEdit *edit) {
    if (!edit) {
        return false;
    }

    const QString text = edit->text();
    if (text.isEmpty()) {
        return false;
    }

    if (!popup()->isVisible()) {
        refreshForText(text);
    }

    const int count = completionCount();
    if (count == 0) {
        return false;
    }

    if (count == 1) {
        setCurrentRow(0);
        const QString completion = currentCompletion();
        edit->setText(completion);
        refreshForText(completion);
        if (completion.endsWith('/')) {
            complete();
        } else {
            popup()->hide();
        }
        return completion != text;
    }

    QStringList candidates;
    candidates.reserve(count);
    for (int i = 0; i < count; ++i) {
        setCurrentRow(i);
        candidates.append(currentCompletion());
    }

    QString common = candidates.first();
    for (int i = 1; i < candidates.size(); ++i) {
        const QString &c = candidates.at(i);
        int j = 0;
        while (j < common.size() && j < c.size() && common.at(j) == c.at(j)) {
            ++j;
        }
        common = common.left(j);
        if (common.isEmpty()) {
            break;
        }
    }

    if (common.length() > text.length()) {
        edit->setText(common);
        refreshForText(common);
        complete();
        return true;
    }

    const QModelIndex cur = popup()->currentIndex();
    int nextRow = 0;
    if (cur.isValid()) {
        nextRow = (cur.row() + 1) % count;
    }
    setCurrentRow(nextRow);
    const QModelIndex nextIdx = completionModel()->index(nextRow, 0);
    popup()->setCurrentIndex(nextIdx);
    popup()->scrollTo(nextIdx);

    edit->setText(currentCompletion());
    if (!popup()->isVisible()) {
        complete();
    }
    return true;
}

QStringList PathCompleter::splitPath(const QString &path) const {
    return QStringList{path};
}

QString PathCompleter::pathFromIndex(const QModelIndex &index) const {
    if (!index.isValid()) {
        return {};
    }

    const QString path = index.data(Qt::EditRole).toString();
    if (!m_usesHomeShorthand) {
        return path;
    }
    return PathUtils::toDisplay(path);
}

}