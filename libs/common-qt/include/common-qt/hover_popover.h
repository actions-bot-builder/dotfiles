#pragma once

#include <QFrame>
#include <QPoint>

class QHideEvent;
class QPaintEvent;
class QShowEvent;
class QTimer;
class QWidget;

namespace CommonUi {

class HoverPopover : public QFrame {
  Q_OBJECT
public:
  explicit HoverPopover(QWidget *parent = nullptr);

  void setContentWidget(QWidget *content);
  void showAt(const QPoint &globalPosition,
              const QPoint &offset = QPoint(14, 16));
  void hideAfter(int delayMsec = 120);
  void cancelHide();

protected:
  void paintEvent(QPaintEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QTimer *m_hideTimer = nullptr;
};

}