#include "common-qt/error_details_dialog.h"

#include "common-qt/theme.h"

#include <common-qt/widgets.h>

namespace CommonUi {

ErrorDetailsDialog::ErrorDetailsDialog(const ApiErrorInfo &error,
                                       QWidget *parent)
    : QDialog(parent), m_error(error) {
  setWindowTitle(QStringLiteral("Request Details"));
  resize(640, 420);
  auto *layout = new QVBoxLayout(this);
  auto *summary = new QLabel(
      QString("%1  %2 %3\n%4\n%5")
          .arg(apiErrorStatusText(error.httpStatus))
          .arg(error.method, error.endpoint, error.errorCode, error.message),
      this);
  summary->setWordWrap(true);
  layout->addWidget(summary);

  auto *diagnostic = new QPlainTextEdit(this);
  diagnostic->setReadOnly(true);
  diagnostic->setLineWrapMode(QPlainTextEdit::NoWrap);
  // The raw response is machine text: the suite's code face, not a stylesheet
  // `monospace` that resolves to whatever fontconfig substitutes.
  applyCodeFont(diagnostic);
  diagnostic->setPlainText(QString::fromUtf8(error.rawResponse));
  layout->addWidget(diagnostic, 1);

  auto *copyButton = new QPushButton(QStringLiteral("Copy Full Error Report"),
                                     this);
  connect(copyButton, &QPushButton::clicked, this, [this]() {
    const QString report =
        QString("%1\n%2 %3\nCode: %4\nMessage: %5\n\n%6")
            .arg(apiErrorStatusText(m_error.httpStatus))
            .arg(m_error.method, m_error.endpoint, m_error.errorCode,
                 m_error.message, QString::fromUtf8(m_error.rawResponse));
    QGuiApplication::clipboard()->setText(report);
  });
  layout->addWidget(copyButton);
}

}