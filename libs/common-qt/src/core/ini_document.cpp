#include "common-qt/ini_document.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace CommonUi {

namespace {

QString escapeValue(const QString &value) {
  QString escaped;
  escaped.reserve(value.size());
  for (const QChar ch : value) {
    switch (ch.unicode()) {
    case '\\':
      escaped += QStringLiteral("\\\\");
      break;
    case '\n':
      escaped += QStringLiteral("\\n");
      break;
    case '\r':
      escaped += QStringLiteral("\\r");
      break;
    default:
      escaped += ch;
      break;
    }
  }
  return escaped;
}

QString unescapeValue(const QString &value) {
  QString unescaped;
  unescaped.reserve(value.size());
  for (int i = 0; i < value.size(); ++i) {
    if (value.at(i) != QLatin1Char('\\') || i + 1 >= value.size()) {
      unescaped += value.at(i);
      continue;
    }
    const QChar next = value.at(++i);
    if (next == QLatin1Char('n')) {
      unescaped += QLatin1Char('\n');
    } else if (next == QLatin1Char('r')) {
      unescaped += QLatin1Char('\r');
    } else {
      unescaped += next;
    }
  }
  return unescaped;
}

void setError(QString *error, const QString &message) {
  if (error) {
    *error = message;
  }
}

} // namespace

void IniDocument::setValue(const QString &section, const QString &key, const QString &value) {
  std::optional<qsizetype> targetIndex = findSectionIndex(section);
  if (!targetIndex) {
    m_sections.append(Section{section, {}});
    targetIndex = m_sections.size() - 1;
  }
  Section &target = m_sections[*targetIndex];
  for (Entry &entry : target.entries) {
    if (entry.key == key) {
      entry.value = value;
      return;
    }
  }
  target.entries.append(Entry{key, value});
}

QString IniDocument::value(const QString &section, const QString &key,
                           const QString &fallback) const {
  const std::optional<qsizetype> targetIndex = findSectionIndex(section);
  if (!targetIndex) {
    return fallback;
  }
  for (const Entry &entry : m_sections[*targetIndex].entries) {
    if (entry.key == key) {
      return entry.value;
    }
  }
  return fallback;
}

bool IniDocument::hasSection(const QString &section) const {
  return findSectionIndex(section).has_value();
}

QStringList IniDocument::sectionNames() const {
  QStringList names;
  names.reserve(m_sections.size());
  for (const Section &section : m_sections) {
    names.append(section.name);
  }
  return names;
}

QString IniDocument::serialize() const {
  QString out;
  for (int i = 0; i < m_sections.size(); ++i) {
    if (i > 0) {
      out += QLatin1Char('\n');
    }
    out += QStringLiteral("[%1]\n").arg(m_sections.at(i).name);
    for (const Entry &entry : m_sections.at(i).entries) {
      out += entry.key + QLatin1Char('=') + escapeValue(entry.value) + QLatin1Char('\n');
    }
  }
  return out;
}

IniDocument IniDocument::parse(const QString &text, QString *error) {
  IniDocument doc;
  QString current;
  const QStringList lines = text.split(QLatin1Char('\n'));
  for (int lineNo = 0; lineNo < lines.size(); ++lineNo) {
    const QString line = lines.at(lineNo).trimmed();
    if (line.isEmpty() || line.startsWith(QLatin1Char('#')) ||
        line.startsWith(QLatin1Char(';'))) {
      continue;
    }
    if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
      current = line.mid(1, line.size() - 2).trimmed();
      if (current.isEmpty()) {
        setError(error, QStringLiteral("line %1 has an empty section name").arg(lineNo + 1));
        return doc;
      }
      if (!doc.findSectionIndex(current)) {
        doc.m_sections.append(Section{current, {}});
      }
      continue;
    }
    const qsizetype equals = line.indexOf(QLatin1Char('='));
    if (equals <= 0) {
      setError(error, QStringLiteral("line %1 is neither a [section] nor key=value: %2")
                          .arg(lineNo + 1)
                          .arg(line));
      return doc;
    }
    if (current.isEmpty()) {
      setError(error, QStringLiteral("line %1 holds a key=value before any [section]")
                          .arg(lineNo + 1));
      return doc;
    }
    doc.setValue(current, line.left(equals).trimmed(), unescapeValue(line.mid(equals + 1).trimmed()));
  }
  return doc;
}

bool IniDocument::readFile(const QString &filePath, IniDocument *out, QString *error) {
  QFile file(filePath);
  if (!file.exists()) {
    setError(error, QStringLiteral("no such file: %1").arg(filePath));
    return false;
  }
  if (!file.open(QIODevice::ReadOnly)) {
    setError(error, QStringLiteral("cannot read %1: %2").arg(filePath, file.errorString()));
    return false;
  }
  QString parseError;
  const IniDocument parsed = parse(QString::fromUtf8(file.readAll()), &parseError);
  if (!parseError.isEmpty()) {
    setError(error, QStringLiteral("%1: %2").arg(filePath, parseError));
    return false;
  }
  if (out) {
    *out = parsed;
  }
  return true;
}

bool IniDocument::writeFile(const QString &filePath, QString *error) const {
  const QString directory = QFileInfo(filePath).absolutePath();
  if (!directory.isEmpty() && !QDir().mkpath(directory)) {
    setError(error, QStringLiteral("cannot create directory %1").arg(directory));
    return false;
  }
  QSaveFile file(filePath);
  if (!file.open(QIODevice::WriteOnly)) {
    setError(error, QStringLiteral("cannot write %1: %2").arg(filePath, file.errorString()));
    return false;
  }
  if (file.write(serialize().toUtf8()) < 0) {
    setError(error, QStringLiteral("cannot write %1: %2").arg(filePath, file.errorString()));
    file.cancelWriting();
    return false;
  }
  if (!file.commit()) {
    setError(error, QStringLiteral("cannot save %1: %2").arg(filePath, file.errorString()));
    return false;
  }
  return true;
}

std::optional<qsizetype> IniDocument::findSectionIndex(const QString &name) const {
  for (qsizetype index = 0; index < m_sections.size(); ++index) {
    if (m_sections.at(index).name == name) {
      return index;
    }
  }
  return std::nullopt;
}

} // namespace CommonUi
