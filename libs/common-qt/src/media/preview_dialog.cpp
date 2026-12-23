#include "common-qt/preview_dialog.h"

#include "common-qt/theme.h"

#include <common-qt/widgets.h>
#include <QWindow>

#include "../ui/style/style_private.h"

namespace CommonUi {

PreviewDialog::PreviewDialog(const QPixmap &pixmap, QWidget *parent)
    : QDialog(parent, Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool),
      m_pixmap(pixmap) {
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_DeleteOnClose);
  setCursor(Qt::PointingHandCursor);

  QScreen *activeScreen = nullptr;
  if (QGuiApplication::focusWindow()) {
    activeScreen = QGuiApplication::focusWindow()->screen();
  }
  if (!activeScreen) {
    activeScreen = QGuiApplication::screenAt(QCursor::pos());
  }
  if (!activeScreen && parent && parent->window()) {
    activeScreen = parent->window()->screen();
  }
  if (!activeScreen) {
    activeScreen = QGuiApplication::primaryScreen();
  }
  if (activeScreen) {
    setGeometry(activeScreen->geometry());
  }

  if (qApp) {
    qApp->installEventFilter(this);
  }
}

PreviewDialog::~PreviewDialog() {
  if (qApp) {
    qApp->removeEventFilter(this);
  }
}

void PreviewDialog::showPreview(const QPixmap &pixmap, const QString &diskPath, QWidget *parent) {
  QPixmap targetPm = pixmap;
  if (!diskPath.isEmpty() && QFile::exists(diskPath)) {
    QPixmap fullPm(diskPath);
    if (!fullPm.isNull()) {
      targetPm = fullPm;
    }
  }
  if (targetPm.isNull()) {
    return;
  }
  auto *dlg = new PreviewDialog(targetPm, parent);
  dlg->show();
  dlg->raise();
  dlg->activateWindow();
}

void PreviewDialog::paintEvent(QPaintEvent *) {
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);

  painter.fillRect(rect(), QColor(0, 0, 0, 185));

  if (m_pixmap.isNull()) {
    return;
  }

  const QRect screenRect = rect();
  const int maxW = std::min(static_cast<int>(screenRect.width() * 0.82), 960);
  const int maxH = std::min(static_cast<int>(screenRect.height() * 0.88), 1100);

  const QSize targetSize = m_pixmap.size().scaled(maxW, maxH, Qt::KeepAspectRatio);
  const QRect posterRect((screenRect.width() - targetSize.width()) / 2,
                         (screenRect.height() - targetSize.height()) / 2, targetSize.width(),
                         targetSize.height());

  painter.setPen(Qt::NoPen);
  painter.setBrush(QColor(0, 0, 0, 110));
  painter.drawRoundedRect(posterRect.adjusted(-4, -4, 4, 4), 10, 10);

  QPainterPath path;
  path.addRoundedRect(posterRect, 8, 8);
  painter.save();
  painter.setClipPath(path);
  painter.drawPixmap(posterRect, m_pixmap.scaled(posterRect.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
  painter.restore();

  StylePrivate::drawInsetShadow(&painter, QRectF(posterRect), 8);
}

void PreviewDialog::mousePressEvent(QMouseEvent *event) {
  event->accept();
  close();
}

void PreviewDialog::keyPressEvent(QKeyEvent *event) {
  event->accept();
  close();
}

void PreviewDialog::changeEvent(QEvent *event) {
  if (event->type() == QEvent::ActivationChange && !isActiveWindow()) {
    close();
  }
  QDialog::changeEvent(event);
}

bool PreviewDialog::eventFilter(QObject *watched, QEvent *event) {
  if (event->type() == QEvent::MouseButtonPress) {
    close();
    return true;
  }
  return QDialog::eventFilter(watched, event);
}

}
