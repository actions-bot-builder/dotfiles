#pragma once

#include "common-qt/api_error.h"

#include <QFrame>
#include <QTimer>

namespace CommonUi {

/// Auto-dismissing notification for failed API requests; click opens details.
class ErrorToast : public QFrame {
  Q_OBJECT
public:
  explicit ErrorToast(const ApiErrorInfo &error, QWidget *parent = nullptr);

signals:
  void clicked(const ApiErrorInfo &error);

protected:
  void mousePressEvent(QMouseEvent *event) override;

private:
  ApiErrorInfo m_error;
  QTimer m_autoDismissTimer;
};

}