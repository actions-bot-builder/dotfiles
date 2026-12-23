#pragma once

/// Printers so GTest diffs show Qt values instead of raw bytes.
/// QtCore only: the domain suites must not drag in Gui.
///
/// Both halves matter: `PrintTo` feeds EXPECT_EQ failures, and the free
/// `operator<<` lets gmock matchers (EXPECT_THAT, Eq, ElementsAre, ...) build
/// their descriptions. They live at global scope because QString does, so
/// gmock's unqualified lookup finds them.

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QStringList>

#include <ostream>

inline std::ostream &operator<<(std::ostream &stream, const QString &value) {
  return stream << value.toStdString();
}

inline std::ostream &operator<<(std::ostream &stream, const QStringList &values) {
  stream << '[';
  for (qsizetype index = 0; index < values.size(); ++index) {
    if (index > 0) {
      stream << ", ";
    }
    stream << values.at(index).toStdString();
  }
  return stream << ']';
}

inline std::ostream &operator<<(std::ostream &stream, const QDate &date) {
  return stream << (date.isValid() ? date.toString(Qt::ISODate).toStdString()
                                   : std::string("QDate(invalid)"));
}

inline std::ostream &operator<<(std::ostream &stream, const QDateTime &instant) {
  return stream << (instant.isValid() ? instant.toString(Qt::ISODateWithMs).toStdString()
                                      : std::string("QDateTime(invalid)"));
}

inline void PrintTo(const QString &value, std::ostream *stream) { *stream << value; }

inline void PrintTo(const QStringList &values, std::ostream *stream) { *stream << values; }

inline void PrintTo(const QDate &date, std::ostream *stream) { *stream << date; }

inline void PrintTo(const QDateTime &instant, std::ostream *stream) { *stream << instant; }
