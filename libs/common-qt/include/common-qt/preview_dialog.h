#pragma once

#include <QDialog>
#include <QPixmap>
#include <QString>

namespace CommonUi {

class PreviewDialog : public QDialog {
  Q_OBJECT
public:
  explicit PreviewDialog(const QPixmap &pixmap, QWidget *parent = nullptr);
  ~PreviewDialog() override;

  static void showPreview(const QPixmap &pixmap,
                          const QString &diskPath = QString(),
                          QWidget *parent = nullptr);

protected:
  void paintEvent(QPaintEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void changeEvent(QEvent *event) override;
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QPixmap m_pixmap;
};

}