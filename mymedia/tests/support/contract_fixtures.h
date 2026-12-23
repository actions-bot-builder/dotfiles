#pragma once

#include <QByteArray>
#include <QFile>
#include <QJsonDocument>
#include <QList>
#include <QString>
#include <QtGlobal>

#include <algorithm>

#ifndef MYMEDIA_CONTRACT_DIR
#error "MYMEDIA_CONTRACT_DIR must point at the daemon's watchlist/contracts directory"
#endif

/// Access to the marked-folders fixture. The directory is supplied by CMake so
/// the test does not hardcode the layout of the daemon tree.
namespace ContractFixtures {

inline QString path(const QString &name) {
  return QString::fromUtf8(MYMEDIA_CONTRACT_DIR) + QLatin1Char('/') + name;
}

inline QByteArray read(const QString &name) {
  QFile file(path(name));
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

/// The first line where `actual` departs from `expected`, so a format regression
/// reports one line instead of two copies of a 300-line file.
inline QString describeDifference(const QByteArray &expected, const QByteArray &actual) {
  if (expected == actual) {
    return {};
  }
  const QList<QByteArray> expectedLines = expected.split('\n');
  const QList<QByteArray> actualLines = actual.split('\n');
  const qsizetype shared = std::min(expectedLines.size(), actualLines.size());
  for (qsizetype index = 0; index < shared; ++index) {
    if (expectedLines.at(index) != actualLines.at(index)) {
      return QStringLiteral("line %1\n  daemon: %2\n  client: %3")
          .arg(index + 1)
          .arg(QString::fromUtf8(expectedLines.at(index)),
               QString::fromUtf8(actualLines.at(index)));
    }
  }
  return QStringLiteral("the file has %1 lines, the client wrote %2")
      .arg(expectedLines.size())
      .arg(actualLines.size());
}

} // namespace ContractFixtures
