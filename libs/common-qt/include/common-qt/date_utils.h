#pragma once

#include <QDate>
#include <QDateTime>
#include <QString>

namespace CommonUi::Dates {

/// Current UTC day. Provider dates are UTC, so a local clock must not shift them.
QDate today();

/// Calendar day of an ISO date or timestamp; invalid for `TBA` or bad input.
QDate day(const QString &value);

/// Instant of an ISO timestamp, with or without milliseconds.
QDateTime instant(const QString &value);

/// Formats a date as `dd/MM/yyyy`, preserving non-date values such as `TBA`.
QString dayMonthYear(const QString &value);

} // namespace CommonUi::Dates
