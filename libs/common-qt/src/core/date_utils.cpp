#include <common-qt/date_utils.h>

namespace CommonUi::Dates {

QDate today() {
  return QDateTime::currentDateTimeUtc().date();
}

QDate day(const QString &value) {
  const QString text = value.trimmed();
  if (text.isEmpty()) {
    return {};
  }
  const QDate date = QDate::fromString(text, Qt::ISODate);
  if (date.isValid()) {
    return date;
  }
  return QDate::fromString(text.left(10), Qt::ISODate);
}

QDateTime instant(const QString &value) {
  const QString text = value.trimmed();
  if (text.isEmpty()) {
    return {};
  }
  const QDateTime parsed = QDateTime::fromString(text, Qt::ISODateWithMs);
  if (parsed.isValid()) {
    return parsed;
  }
  return QDateTime::fromString(text, Qt::ISODate);
}

QString dayMonthYear(const QString &value) {
  if (value.trimmed().isEmpty()) {
    return {};
  }
  const QDate date = day(value);
  return date.isValid() ? date.toString(QString::fromLatin1("dd/MM/yyyy")) : value;
}

} // namespace CommonUi::Dates
