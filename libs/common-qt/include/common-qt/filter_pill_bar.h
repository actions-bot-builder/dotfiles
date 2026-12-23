#pragma once

#include <QHash>
#include <QIcon>
#include <QList>
#include <QWidget>

class QButtonGroup;
class QHBoxLayout;
class QPushButton;

namespace CommonUi {

/// Row of theme-styled filter pills with one selected at a time and optional
/// count badges.

class FilterPillBar : public QWidget {
  Q_OBJECT
public:
  explicit FilterPillBar(QWidget *parent = nullptr);

  /// Adds a pill and returns its button. Ids must be unique inside one bar; a
  /// negative id picks the next free one.
  QPushButton *addPill(int id, const QString &label, const QIcon &icon = QIcon(),
                       const QString &tooltip = QString());

  QPushButton *pill(int id) const;
  QList<QPushButton *> pills() const;

  int checkedId() const;
  /// Checks the pill with `id`; -1 clears the selection.
  void setCheckedId(int id);

  /// Appends " (count)" to the pill's label; a negative count removes it.
  void setPillBadge(int id, int count);
  int pillBadge(int id) const;

  void setPillVisible(int id, bool visible);

  /// Adds a widget after the pills, before the trailing stretch (for actions
  /// that belong on the filter row).
  void addTrailingWidget(QWidget *widget, int stretch = 0);

  void setSpacing(int spacing);
  int spacing() const;

  void setExclusive(bool exclusive);
  bool isExclusive() const;

signals:
  void selectionChanged(int id);

private:
  void applyText(int id);

  QHBoxLayout *m_layout = nullptr;
  QButtonGroup *m_group = nullptr;
  QHash<int, QPushButton *> m_buttons;
  QHash<int, QString> m_labels;
  QHash<int, int> m_badges;
  QList<int> m_order;
  int m_nextId = 0;
};

}
