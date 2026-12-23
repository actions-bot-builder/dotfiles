#pragma once

#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <utility>

namespace CommonUi {

/// Minimal ordered `[section]` / `key=value` document for `.conf` files that
/// want ini-shaped sections without QSettings' rewriting and platform stores.
/// Values are escaped so a display name containing newlines survives a round
/// trip; unknown sections and keys are preserved so a newer writer stays
/// readable by an older reader.
class IniDocument {
public:
  void setValue(const QString &section, const QString &key, const QString &value);
  QString value(const QString &section, const QString &key,
                const QString &fallback = QString()) const;
  bool hasSection(const QString &section) const;
  QStringList sectionNames() const;

  QString serialize() const;

  /// Parses `text`; on a malformed line the returned document holds what was
  /// read so far and `error` explains where it stopped.
  static IniDocument parse(const QString &text, QString *error = nullptr);
  static bool readFile(const QString &filePath, IniDocument *out, QString *error = nullptr);
  bool writeFile(const QString &filePath, QString *error = nullptr) const;

private:
  struct Entry {
    QString key;
    QString value;
  };
  struct Section {
    QString name;
    QList<Entry> entries;
  };

  std::optional<qsizetype> findSectionIndex(const QString &name) const;

  QList<Section> m_sections;
};

} // namespace CommonUi
