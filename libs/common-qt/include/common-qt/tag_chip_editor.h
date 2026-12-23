#pragma once

#include <common-qt/state_history.h>

#include <QStringList>
#include <QWidget>

class QLineEdit;
class QPushButton;

namespace CommonUi {

class ChipFlowLayout;
class TagPopupBox;

/// Row of removable tag chips with an optional "add" affordance.
///
/// Suggestions mode: fixed list, the add button opens TagPopupBox (watchlist/
/// add-show/bookmark dialogs). Free-form mode: no suggestions, an inline edit
/// accepts any tag on Enter or comma (zettelkasten note editor).
///
/// Callers own the tags; tagsChanged() fires on every add/remove, so the
/// parent can persist without rebuilding the chips. Ctrl+Z and Ctrl+Shift+Z
/// undo and redo the editor's own add/remove edits while its focus is inside
/// the component; setTags() is an external sync and starts a fresh history.
class TagChipEditor : public QWidget {
  Q_OBJECT
public:
  explicit TagChipEditor(QWidget *parent = nullptr);

  QStringList tags() const { return m_tags; }
  void setTags(const QStringList &tags);

  /// Enables the popup button when non-empty.
  void setSuggestions(const QStringList &suggestions);
  QStringList suggestions() const { return m_suggestions; }

  /// Allows tags outside the suggestion list; the inline input then shows
  /// even without suggestions.
  void setAllowCustomTags(bool allowed);
  bool allowsCustomTags() const { return m_allowCustomTags; }

  /// Read-only editors show chips without remove buttons or inputs.
  void setEditable(bool editable);
  bool isEditable() const { return m_editable; }

  /// Caps one chip row at `width` pixels; tags that no longer fit wrap onto
  /// the following row. 0 (default) keeps the row as wide as its chips and
  /// only wraps when the parent gives the editor less room.
  void setMaxRowWidth(int width);
  int maxRowWidth() const;

  /// Adds a tag (trimmed, de-duplicated case-insensitively) and emits
  /// tagsChanged() when it was not already present.
  bool addTag(const QString &tag);
  bool removeTag(const QString &tag);

  bool canUndo() const { return m_history.canUndo(); }
  bool canRedo() const { return m_history.canRedo(); }
  /// Revert/restore one add/remove edit; both emit tagsChanged().
  void undo();
  void redo();

  QSize sizeHint() const override;
  bool hasHeightForWidth() const override { return true; }
  int heightForWidth(int width) const override;

signals:
  void tagsChanged(const QStringList &tags);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void rebuild();
  void applyTags(const QStringList &tags);
  void openSuggestionPopup();
  void commitInlineInput();
  QWidget *createChip(const QString &tag);
  bool insertTag(const QString &tag);
  bool deleteTag(const QString &tag);

  QStringList m_tags;
  QStringList m_suggestions;
  bool m_allowCustomTags = false;
  bool m_editable = true;
  StateHistory<QStringList> m_history;

  ChipFlowLayout *m_chipLayout = nullptr;
  QLineEdit *m_inlineInput = nullptr;
  QPushButton *m_addButton = nullptr;
};

}