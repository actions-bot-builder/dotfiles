#pragma once

#include <QFrame>
#include <QHash>
#include <QLineEdit>
#include <QPushButton>
#include <QStringList>

namespace CommonUi {

class SelectionPopupBox : public QFrame {
  Q_OBJECT
public:
  SelectionPopupBox(
      const QStringList &items, const QStringList &selectedItems,
      QWidget *parent = nullptr, bool singleSelection = false,
      const QString &title = QStringLiteral("Select:"),
      const QString &searchPlaceholder = QStringLiteral("Filter..."),
      bool showClearOption = false,
      const QString &clearOptionLabel = QStringLiteral("All"),
      int sentinelItemCount = 0);

  QStringList selectedItems() const { return m_selected; }
  void focusSearch();

signals:
  void selectionChanged(const QStringList &selected);

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;

  /// Lets subclasses replace the default selected-first item order. Called
  /// from the base constructor, so only base-initialised state is visible.
  virtual QStringList reorderItems(const QStringList &items) const;

  QString m_titleText;

private:
  void toggleItem(const QString &item);
  void updateButtonVisual(const QString &item);

  QStringList m_items;
  QStringList m_selected;
  int m_sentinelItemCount = 0;
  bool m_singleSelection = false;
  bool m_initialSelectionChanged = false;
  QLineEdit *m_search = nullptr;
  QHash<QString, QPushButton *> m_buttons;
};

class TagPopupBox : public SelectionPopupBox {
  Q_OBJECT
public:
  TagPopupBox(const QStringList &availableTags,
              const QStringList &selectedTags, QWidget *parent = nullptr,
              bool singleSelection = false,
              const QString &title = QStringLiteral("Select Tags:"),
              int sentinelItemCount = 0, bool showAllOption = false);

  QStringList selectedTags() const { return selectedItems(); }

protected:
  /// Filter popups pin the caller's special first option and alphabetise the
  /// rest; tag editors keep the default selected-first order.
  QStringList reorderItems(const QStringList &items) const override;

signals:
  void tagsChanged(const QStringList &selected);
};

}
