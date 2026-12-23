#pragma once

/// Printers for QtGui values used by GoogleTest/GoogleMock diagnostics.
/// Keep these separate from gtest_printers.h so QtCore-only domain suites do
/// not acquire a QtGui dependency.
///
/// `PrintTo` feeds EXPECT_EQ failures; the free `operator<<` lets gmock
/// matchers build readable descriptions. They live at global scope because
/// QColor and QRect do.

#include <QColor>
#include <QRect>

#include <ostream>
#include <string>

inline std::ostream &operator<<(std::ostream &stream, const QColor &color) {
  if (!color.isValid()) {
    return stream << "QColor(invalid)";
  }
  return stream << "QColor(" << color.name(QColor::HexArgb).toStdString() << ')';
}

inline std::ostream &operator<<(std::ostream &stream, const QRect &rect) {
  return stream << "QRect(" << rect.x() << ", " << rect.y() << ", " << rect.width() << ", "
                << rect.height() << ')';
}

inline void PrintTo(const QColor &color, std::ostream *stream) { *stream << color; }

inline void PrintTo(const QRect &rect, std::ostream *stream) { *stream << rect; }
