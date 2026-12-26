#pragma once

#include <QColor>
#include <QHash>
#include <QList>
#include <QWidget>

class QButtonGroup;
class QPushButton;

namespace CommonUi {

/// Button height. `M` = theme's regular button, `S` = compact SmallButton for dense rows.
enum class ButtonSize { M, S };

/// Row of connected buttons sharing one border. Variant fills and shading follow
/// each button's segment shape, so decorated buttons keep square shared corners.
class ButtonGroup : public QWidget {
  Q_OBJECT
public:
  explicit ButtonGroup(ButtonSize size = ButtonSize::S, QWidget *parent = nullptr);

  ButtonSize buttonSize() const { return m_size; }

  /// Adds button; negative `id` picks next free id. IDs must be unique per group.
  QPushButton *addButton(const QString &text, int id = -1, bool checkable = true);
  /// Adds `button` (a QPushButton subclass) with the same segment styling.
  QPushButton *addButton(QPushButton *button, int id = -1, bool checkable = true);
  QPushButton *button(int id) const;
  QList<QPushButton *> buttons() const;

  int checkedId() const;

  /// Checked button background color (defaults to ColorRole::Selection). Label ink adapts to
  /// the current fill, including hover and held states.
  void setToggleColor(QPushButton *button, const QColor &color);
  void setToggleColor(int id, const QColor &color);
  QColor toggleColor(QPushButton *button) const;
  QColor toggleColor(int id) const;

  /// Checks button `id`; -1 clears selection.
  void setCheckedId(int id);
  void setExclusive(bool exclusive);
  bool isExclusive() const;

  /// Pins `button` on top so its shared edges stay its own color.
  /// Use when segment color differs (e.g. play=green, pause=red).
  void setPinnedButton(QPushButton *button);
  QPushButton *pinnedButton() const { return m_pinned; }

signals:
  void buttonClicked(int id);

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void applySegmentStyles();
  /// Restores layout order, then raises checked, then pinned button.
  void restoreSegmentOrder();

  ButtonSize m_size;
  QButtonGroup *m_group = nullptr;
  QList<QPushButton *> m_buttons;
  QHash<QPushButton *, QColor> m_toggleColors;
  QPushButton *m_pinned = nullptr;
};

}
