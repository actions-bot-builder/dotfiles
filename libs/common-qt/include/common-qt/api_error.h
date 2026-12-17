#pragma once

#include <QByteArray>
#include <QMetaType>
#include <QString>

namespace CommonUi {

/// Structured description of a failed HTTP/API request for diagnostics and deduplication.
struct ApiErrorInfo {
  int httpStatus = 0;
  QString endpoint;
  QString method;
  QString errorCode;
  QString message;
  QByteArray rawResponse;
};

inline QString apiErrorStatusText(int status) {
  return status > 0 ? QStringLiteral("HTTP %1").arg(status)
                    : QStringLiteral("Network error");
}

}
Q_DECLARE_METATYPE(CommonUi::ApiErrorInfo)
