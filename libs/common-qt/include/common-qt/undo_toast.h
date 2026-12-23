#pragma once

#include <QFrame>
#include <QString>
#include <QTimer>

namespace CommonUi {

/// Bottom-of-window notification offering to undo a destructive action.
class UndoToast : public QFrame {
  Q_OBJECT
public:
  explicit UndoToast(const QString &title, QWidget *parent = nullptr);

  QString title() const { return m_title; }

protected:
  void paintEvent(QPaintEvent *event) override;

signals:
  void undoRequested();
  void dismissed(UndoToast *toast);

private:
  QString m_title;
  QTimer m_timer;
};

}