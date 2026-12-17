#pragma once

#include <common-qt/standard_list_item_delegate.h>

#include <QAbstractItemView>
#include <QCompleter>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QModelIndex>
#include <QPointer>
#include <QRect>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QString>
#include <QStringList>

#include <utility>

namespace CommonUi {

/// Autocompletes template variables (e.g. `{watched}`, `{latest}`) in a QLineEdit.
///
/// Triggered on demand via Ctrl+Space. Variable names can be provided with or without
/// surrounding delimiters (e.g. "watched" or "{watched}"). When selected, the variable
/// is inserted with `{}` delimiters, replacing any partial token under the cursor without
/// disturbing the rest of the template text.
class TemplateCompleter : public QCompleter {
public:
  struct Variable {
    QString name;
    QString description;

    Variable() = default;
    explicit Variable(QString n) : name(std::move(n)) {}
    Variable(QString n, QString d) : name(std::move(n)), description(std::move(d)) {}
    bool operator==(const Variable &other) const {
      return name == other.name && description == other.description;
    }
  };

  explicit TemplateCompleter(QObject *parent = nullptr)
      : QCompleter(parent), m_model(new QStandardItemModel(this)) {
    init();
  }

  explicit TemplateCompleter(const QStringList &variables, QObject *parent = nullptr)
      : QCompleter(parent), m_model(new QStandardItemModel(this)) {
    init();
    setVariables(variables);
  }

  explicit TemplateCompleter(const QList<Variable> &variables, QObject *parent = nullptr)
      : QCompleter(parent), m_model(new QStandardItemModel(this)) {
    init();
    setVariables(variables);
  }

  ~TemplateCompleter() override = default;

  void setDelimiters(const QString &prefix, const QString &suffix) {
    m_prefixDelimiter = prefix;
    m_suffixDelimiter = suffix;
    rebuildModel();
  }

  QString prefixDelimiter() const { return m_prefixDelimiter; }
  QString suffixDelimiter() const { return m_suffixDelimiter; }

  void setVariables(const QList<Variable> &variables) {
    m_variables = variables;
    rebuildModel();
  }

  void setVariables(const QStringList &variables) {
    QList<Variable> list;
    list.reserve(variables.size());
    for (const QString &v : variables) {
      list.append(Variable(v));
    }
    setVariables(list);
  }

  QList<Variable> variables() const { return m_variables; }

  QStringList variableNames() const {
    QStringList names;
    names.reserve(m_variables.size());
    for (const auto &v : m_variables) {
      names.append(cleanName(v.name));
    }
    return names;
  }

  QLineEdit *editor() const { return m_editor; }

  /// Attaches this completer to `edit`. Ctrl+Space opens completions at the cursor.
  void attachTo(QLineEdit *edit) {
    if (m_editor == edit) {
      return;
    }
    if (m_editor) {
      m_editor->removeEventFilter(this);
      m_editor->setCompleter(nullptr);
      disconnect(m_editor, nullptr, this, nullptr);
    }
    m_editor = edit;
    if (!m_editor) {
      return;
    }

    setWidget(m_editor);
    if (m_editor->window() && popup()) {
      popup()->setParent(m_editor->window(), Qt::Popup);
    }
    m_editor->installEventFilter(this);

    connect(m_editor, &QLineEdit::textEdited, this, [this](const QString &) {
      if (popup() && popup()->isVisible()) {
        updatePrefixAndFilter();
        if (completionCount() == 0) {
          popup()->hide();
        }
      } else if (m_editor && m_editor->cursorPosition() > 0 &&
                 m_editor->text().at(m_editor->cursorPosition() - 1) == '{') {
        showCompletions();
      }
    });

    if (popup()) {
      popup()->setItemDelegate(new CommonUi::StandardListItemDelegate(popup()));
    }
  }

  /// Opens the completion popup at the cursor position in the attached editor.
  void showCompletions() {
    showCompletionsWithLimit(0);
  }

  void insertCompletion(const QString &rawVar) {
    if (!m_editor) {
      return;
    }
    const QString var = cleanName(rawVar);
    if (var.isEmpty()) {
      return;
    }

    const TokenRange range = currentTokenRange();
    const QString token = m_prefixDelimiter + var + m_suffixDelimiter;
    const int start = range.start >= 0 ? range.start : m_editor->cursorPosition();
    const int len =
        (range.end >= range.start && range.start >= 0) ? (range.end - range.start) : 0;

    m_editor->setSelection(start, len);
    m_editor->insert(token);
    m_editor->deselect();
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    // Test the event type first: a widget gets events while its derived part is
    // already destroyed, and comparing a QPointer<QLineEdit> downcasts the
    // watched object, which is undefined once it is no longer a QLineEdit.
    if (event->type() == QEvent::KeyPress && watched == m_editor) {
      auto *keyEvent = static_cast<QKeyEvent *>(event);
      if (keyEvent->key() == Qt::Key_Space && (keyEvent->modifiers() & Qt::ControlModifier)) {
        showCompletionsWithLimit(3);
        return true;
      }

      if (popup() && popup()->isVisible()) {
        if (keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Return ||
            keyEvent->key() == Qt::Key_Tab) {
          QModelIndex cur = popup()->currentIndex();
          if (!cur.isValid() && completionCount() > 0) {
            cur = completionModel()->index(0, 0);
          }
          if (cur.isValid()) {
            const QString varName = cur.data(Qt::UserRole).toString();
            popup()->hide();
            insertCompletion(varName);
            return true;
          }
        } else if (keyEvent->key() == Qt::Key_Escape) {
          popup()->hide();
          return true;
        } else if (keyEvent->key() == Qt::Key_Down || keyEvent->key() == Qt::Key_Up) {
          const int count = completionModel() ? completionModel()->rowCount() : 0;
          if (count > 0) {
            int row = popup()->currentIndex().isValid() ? popup()->currentIndex().row() : 0;
            if (keyEvent->key() == Qt::Key_Down) {
              row = (row + 1) % count;
            } else {
              row = (row - 1 + count) % count;
            }
            const QModelIndex nextIdx = completionModel()->index(row, 0);
            popup()->setCurrentIndex(nextIdx);
            popup()->scrollTo(nextIdx);
            return true;
          }
        }
      }
    }
    return QCompleter::eventFilter(watched, event);
  }

  QStringList splitPath(const QString &path) const override {
    return {cleanName(path)};
  }

  QString pathFromIndex(const QModelIndex &index) const override {
    return index.data(Qt::UserRole).toString();
  }

private:
  void showCompletionsWithLimit(int maxVisibleItems) {
    if (!m_editor) {
      return;
    }
    if (m_editor->window() && popup() && popup()->parent() != m_editor->window()) {
      popup()->setParent(m_editor->window(), Qt::Popup);
    }
    updatePrefixAndFilter();
    if (completionCount() > 0) {
      if (popup()) {
        popup()->setMinimumWidth(qMax(m_editor->width(), 260));
      }
      const int previousMaxVisibleItems = this->maxVisibleItems();
      if (maxVisibleItems > 0) {
        setMaxVisibleItems(maxVisibleItems);
      }
      complete();
      if (maxVisibleItems > 0) {
        setMaxVisibleItems(previousMaxVisibleItems);
      }
      if (popup() && completionModel() && completionModel()->rowCount() > 0) {
        const QModelIndex first = completionModel()->index(0, 0);
        popup()->setCurrentIndex(first);
        popup()->scrollTo(first);
      }
    }
  }
  struct TokenRange {
    int start = -1;
    int end = -1;
    QString prefix;
  };

  void init() {
    setCompletionRole(Qt::UserRole);
    setCaseSensitivity(Qt::CaseInsensitive);
    setFilterMode(Qt::MatchContains);
    setModel(m_model);

    if (popup()) {
      connect(popup(), &QAbstractItemView::clicked, this, [this](const QModelIndex &idx) {
        if (idx.isValid()) {
          const QString varName = idx.data(Qt::UserRole).toString();
          popup()->hide();
          insertCompletion(varName);
        }
      });
    }
  }

  QString cleanName(const QString &raw) const {
    QString clean = raw.trimmed();
    if (clean.startsWith(m_prefixDelimiter)) {
      clean.remove(0, m_prefixDelimiter.length());
    }
    if (clean.endsWith(m_suffixDelimiter)) {
      clean.chop(m_suffixDelimiter.length());
    }
    return clean.trimmed();
  }

  void rebuildModel() {
    m_model->clear();
    for (const auto &var : m_variables) {
      const QString clean = cleanName(var.name);
      if (clean.isEmpty()) {
        continue;
      }

      const QString token = m_prefixDelimiter + clean + m_suffixDelimiter;
      auto *item = new QStandardItem(token);
      item->setData(clean, Qt::UserRole);
      item->setData(token, Qt::DisplayRole);
      if (!var.description.isEmpty()) {
        item->setData(var.description, CommonUi::SubtitleRole);
        item->setData(true, CommonUi::SubtitleOnSecondLineRole);
        item->setToolTip(var.description);
      }
      m_model->appendRow(item);
    }
  }

  TokenRange currentTokenRange() const {
    TokenRange range;
    if (!m_editor) {
      return range;
    }
    const QString text = m_editor->text();
    const int pos = m_editor->cursorPosition();

    // 1. Look backwards from cursor - 1 to find an opening delimiter '{'
    int openBrace = -1;
    for (int i = pos - 1; i >= 0; --i) {
      const QChar c = text.at(i);
      if (c == '}' || c == '\n') {
        break;
      }
      if (c == '{') {
        openBrace = i;
        break;
      }
      if (!c.isLetterOrNumber() && c != '_') {
        break;
      }
    }

    if (openBrace >= 0) {
      range.start = openBrace;
      range.prefix = text.mid(openBrace + 1, pos - (openBrace + 1));
      int forward = pos;
      while (forward < text.length() &&
             (text.at(forward).isLetterOrNumber() || text.at(forward) == '_')) {
        ++forward;
      }
      if (forward < text.length() && text.at(forward) == '}') {
        ++forward;
      }
      range.end = forward;
      return range;
    }

    // 2. No unclosed '{': cursor is at an insertion point in the template text.
    range.start = pos;
    range.end = pos;
    range.prefix = QString();
    return range;
  }

  void updatePrefixAndFilter() {
    if (!m_editor) {
      return;
    }
    const TokenRange range = currentTokenRange();
    setCompletionPrefix(range.prefix);
  }

  QPointer<QLineEdit> m_editor;
  QStandardItemModel *m_model = nullptr;
  QList<Variable> m_variables;
  QString m_prefixDelimiter = QStringLiteral("{");
  QString m_suffixDelimiter = QStringLiteral("}");
};

}
using CommonUi::TemplateCompleter;
