#pragma once

#include "common-qt/api_error.h"

#include <QDialog>

namespace CommonUi {

/// Shows the raw response and a copyable report for a failed API request.
class ErrorDetailsDialog : public QDialog {
  Q_OBJECT
public:
  explicit ErrorDetailsDialog(const ApiErrorInfo &error,
                              QWidget *parent = nullptr);

private:
  ApiErrorInfo m_error;
};

}