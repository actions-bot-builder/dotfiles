#include "common-qt/error_toast.h"

#include "common-qt/theme.h"

#include <common-qt/widgets.h>

namespace CommonUi {

ErrorToast::ErrorToast(const ApiErrorInfo &error, QWidget *parent)
    : QFrame(parent), m_error(error) {
  setFrameShape(QFrame::StyledPanel);
  setCursor(Qt::PointingHandCursor);
  // A red-washed panel with a danger hairline: the colours are the toast's, the
  // radius and painting stay the style's.
  setInstanceColors(this, tintedSurface(themeColor(ColorRole::Error), 0.18),
                    themeColor(ColorRole::ErrorText));
  setInstanceRadius(this, qMax(0, currentThemeConfig().cornerRadiusPx - 1));
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(10, 8, 10, 8);
  auto *label =
      new QLabel(error.message.isEmpty() ? QStringLiteral("Request failed") : error.message, this);
  label->setWordWrap(true);
  layout->addWidget(label);
  m_autoDismissTimer.setSingleShot(true);
  m_autoDismissTimer.setInterval(8000);
  connect(&m_autoDismissTimer, &QTimer::timeout, this, &QWidget::deleteLater);
  m_autoDismissTimer.start();
}

void ErrorToast::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton) {
    emit clicked(m_error);
    event->accept();
    return;
  }
  QFrame::mousePressEvent(event);
}

}