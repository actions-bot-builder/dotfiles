#pragma once

#include <QStyledItemDelegate>
#include <QStringList>

#include <functional>

class QComboBox;

namespace CommonUi {

/// In-place dropdown editor for a table cell.
class ComboBoxDelegate : public QStyledItemDelegate {
  Q_OBJECT

public:
  using OptionsProvider = std::function<QStringList(const QModelIndex &index)>;
  /// Called with the option the user chose instead of writing it to the model.
  using SelectionHandler = std::function<void(const QModelIndex &index, const QString &choice)>;
  /// Called on a freshly built editor once its options are in place, so a
  /// caller can decorate the dropdown (subtitles, row heights) without a
  /// second delegate class.
  using EditorDecorator = std::function<void(QComboBox *combo)>;

  explicit ComboBoxDelegate(QStringList options, QObject *parent = nullptr);
  explicit ComboBoxDelegate(OptionsProvider optionsProvider, QObject *parent = nullptr);

  QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem &option,
                        const QModelIndex &index) const override;
  void setEditorData(QWidget *editor, const QModelIndex &index) const override;
  void setModelData(QWidget *editor, QAbstractItemModel *model,
                    const QModelIndex &index) const override;
  void updateEditorGeometry(QWidget *editor, const QStyleOptionViewItem &option,
                            const QModelIndex &index) const override;

  /// Minimum editor width in pixels; dropdown text is never elided.
  void setMinimumEditorWidth(int width);
  int minimumEditorWidth() const { return m_minimumWidth; }

  /// Role the current value is read from and written back to.
  void setValueRole(int role);
  int valueRole() const { return m_valueRole; }

  /// Turns the dropdown into a menu of actions: the chosen option goes to
  /// `handler` instead of the model, with the cell's value as the placeholder.
  void setSelectionHandler(SelectionHandler handler);

  /// Decorates every editor this delegate creates; see EditorDecorator.
  void setEditorDecorator(EditorDecorator decorator);

private:
  QStringList optionsFor(const QModelIndex &index) const;

  QStringList m_options;
  OptionsProvider m_optionsProvider;
  SelectionHandler m_selectionHandler;
  EditorDecorator m_editorDecorator;
  int m_minimumWidth = 130;
  int m_valueRole = Qt::EditRole;
};

}