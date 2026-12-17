#pragma once

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QList>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <functional>
#include <optional>
#include <tuple>
#include <type_traits>

namespace CommonUi {

namespace JsonMapping {

template <typename Owner, typename Member> struct Field {
  const char *key;
  Member Owner::*member;
  bool omitEmpty = true;
};

template <typename Owner, typename Member>
constexpr Field<Owner, Member> field(const char *key, Member Owner::*member,
                                     bool omitEmpty = true) {
  return {key, member, omitEmpty};
}

template <typename T> struct OptionalTraits {
  static constexpr bool isOptional = false;
};
template <typename T> struct OptionalTraits<std::optional<T>> {
  static constexpr bool isOptional = true;
  using Value = T;
};

template <typename T> struct ListTraits {
  static constexpr bool isList = false;
};
template <typename T> struct ListTraits<QList<T>> {
  static constexpr bool isList = true;
  using Value = T;
};

template <typename T> struct StringHashTraits {
  static constexpr bool isStringHash = false;
};
template <> struct StringHashTraits<QHash<QString, QString>> {
  static constexpr bool isStringHash = true;
};

template <typename T, typename = void> struct HasJsonFields : std::false_type {};
template <typename T>
struct HasJsonFields<T, std::void_t<decltype(T::jsonFields())>> : std::true_type {};

/// Table a type is encoded and decoded with. Generated code specialises this so
/// a struct whose table comes from the wire schema still nests inside types that
/// declare their own `jsonFields()`.
template <typename T> struct Fields {
  static constexpr bool present = HasJsonFields<T>::value;
  static constexpr auto &get() { return T::jsonFields(); }
};

template <typename Object, typename... Members>
QJsonObject toObject(const Object &value, const std::tuple<Members...> &fields);
template <typename Object, typename... Members>
void readInto(const QJsonObject &json, Object &value, const std::tuple<Members...> &fields);

template <typename T> bool isEmpty(const T &value) {
  if constexpr (OptionalTraits<T>::isOptional) {
    return !value.has_value();
  } else if constexpr (std::is_same_v<T, QString> || std::is_same_v<T, QStringList>) {
    return value.isEmpty();
  } else if constexpr (std::is_same_v<T, QDateTime> || std::is_same_v<T, QColor>) {
    return !value.isValid();
  } else if constexpr (std::is_same_v<T, QByteArray>) {
    return value.isEmpty();
  } else if constexpr (std::is_same_v<T, QJsonValue>) {
    return value.isUndefined() || value.isNull();
  } else if constexpr (std::is_same_v<T, bool>) {
    return !value;
  }
  return false;
}

template <typename T> QJsonValue encode(const T &value) {
  if constexpr (OptionalTraits<T>::isOptional) {
    return value ? encode(*value) : QJsonValue(QJsonValue::Null);
  } else if constexpr (std::is_same_v<T, QDateTime>) {
    return value.toUTC().toString(Qt::ISODate);
  } else if constexpr (std::is_same_v<T, QColor>) {
    return value.name();
  } else if constexpr (std::is_same_v<T, QStringList>) {
    return QJsonArray::fromStringList(value);
  } else if constexpr (std::is_same_v<T, QByteArray>) {
    return QString::fromLatin1(value.toBase64());
  } else if constexpr (StringHashTraits<T>::isStringHash) {
    QJsonObject object;
    for (auto it = value.cbegin(); it != value.cend(); ++it) {
      object.insert(it.key(), it.value());
    }
    return object;
  } else if constexpr (ListTraits<T>::isList) {
    QJsonArray array;
    for (const auto &entry : value) {
      array.append(encode(entry));
    }
    return array;
  } else if constexpr (Fields<T>::present) {
    return toObject(value, Fields<T>::get());
  } else if constexpr (std::is_same_v<T, QJsonValue>) {
    return value;
  } else if constexpr (std::is_enum_v<T>) {
    return QJsonValue(static_cast<int>(value));
  } else if constexpr (std::is_floating_point_v<T>) {
    return QJsonValue(value);
  } else if constexpr (std::is_integral_v<T> && sizeof(T) > sizeof(int)) {
    if constexpr (std::is_signed_v<T>) {
      return QJsonValue(static_cast<qint64>(value));
    } else {
      return QJsonValue(static_cast<double>(value));
    }
  } else {
    return QJsonValue::fromVariant(QVariant::fromValue(value));
  }
}

template <typename T> T decode(const QJsonValue &value) {
  if constexpr (OptionalTraits<T>::isOptional) {
    using Value = typename OptionalTraits<T>::Value;
    if (value.isNull() || value.isUndefined())
      return std::nullopt;
    return T{decode<Value>(value)};
  } else if constexpr (std::is_same_v<T, QString>) {
    return value.toString();
  } else if constexpr (std::is_same_v<T, QDateTime>) {
    return QDateTime::fromString(value.toString(), Qt::ISODate);
  } else if constexpr (std::is_same_v<T, QColor>) {
    return QColor(value.toString());
  } else if constexpr (std::is_same_v<T, QStringList>) {
    QStringList result;
    const QJsonArray array = value.toArray();
    for (const auto &entry : array) {
      if (entry.isString())
        result.append(entry.toString());
    }
    return result;
  } else if constexpr (std::is_same_v<T, QByteArray>) {
    return QByteArray::fromBase64(value.toString().toLatin1());
  } else if constexpr (StringHashTraits<T>::isStringHash) {
    QHash<QString, QString> result;
    const QJsonObject object = value.toObject();
    for (auto it = object.cbegin(); it != object.cend(); ++it) {
      result.insert(it.key(), it.value().toString());
    }
    return result;
  } else if constexpr (ListTraits<T>::isList) {
    using Element = typename ListTraits<T>::Value;
    QList<Element> result;
    const QJsonArray array = value.toArray();
    for (const auto &entry : array) {
      result.append(decode<Element>(entry));
    }
    return result;
  } else if constexpr (Fields<T>::present) {
    T result{};
    readInto(value.toObject(), result, Fields<T>::get());
    return result;
  } else if constexpr (std::is_same_v<T, QJsonValue>) {
    return value;
  } else if constexpr (std::is_enum_v<T>) {
    return static_cast<T>(value.toInt());
  } else if constexpr (std::is_same_v<T, bool>) {
    return value.toBool();
  } else if constexpr (std::is_floating_point_v<T>) {
    return value.toDouble();
  } else if constexpr (std::is_integral_v<T> && sizeof(T) > sizeof(int)) {
    if constexpr (std::is_signed_v<T>) {
      return static_cast<T>(value.toInteger());
    } else {
      return static_cast<T>(value.toDouble());
    }
  } else if constexpr (std::is_integral_v<T>) {
    return static_cast<T>(value.toInt());
  } else {
    static_assert(!sizeof(T), "Unsupported JSON mapping type");
  }
}

template <typename Object, typename... Members>
QJsonObject toObject(const Object &value, const std::tuple<Members...> &fields) {
  QJsonObject object;
  std::apply(
      [&object, &value](const auto &...entry) {
        (
            [&] {
              const auto &member = value.*(entry.member);
              if (!entry.omitEmpty || !isEmpty(member)) {
                object[QLatin1String(entry.key)] = encode(member);
              }
            }(),
            ...);
      },
      fields);
  return object;
}

template <typename Object, typename... Members>
void readInto(const QJsonObject &json, Object &value, const std::tuple<Members...> &fields) {
  std::apply(
      [&json, &value](const auto &...entry) {
        (
            [&] {
              const QLatin1String key(entry.key);
              if (json.contains(key)) {
                value.*(entry.member) =
                    decode<std::remove_cvref_t<decltype(value.*(entry.member))>>(json.value(key));
              }
            }(),
            ...);
      },
      fields);
}

template <typename Object, typename... Members>
Object fromObject(const QJsonObject &json, const std::tuple<Members...> &fields) {
  Object value;
  readInto(json, value, fields);
  return value;
}

/// Comparing through the table means a field the struct gains cannot be left out
/// of a hand-written "did this change?" check.
template <typename Object, typename... Members>
bool equals(const Object &a, const Object &b, const std::tuple<Members...> &fields) {
  bool equal = true;
  std::apply(
      [&a, &b, &equal](const auto &...entry) {
        ((equal = equal && (a.*(entry.member)) == (b.*(entry.member))), ...);
      },
      fields);
  return equal;
}

/// Decodes with the type's table: `T::jsonFields()` or its generated
/// `Fields<T>` specialisation.
template <typename T> T fromJson(const QJsonObject &json) {
  static_assert(Fields<T>::present,
                "no JSON field table: declare T::jsonFields() or specialise Fields<T>");
  T value{};
  readInto(json, value, Fields<T>::get());
  return value;
}

}
/// Reader/writer for the small JSON state files under $XDG_CONFIG_HOME/<app>
/// and $XDG_DATA_HOME/<app>. Writes are atomic; reads of missing or invalid
/// files return an empty object.
class JsonStore {
public:
  /// $XDG_CONFIG_HOME/<app>, falling back to ~/.config/<app>.
  static QString configDir(const QString &appName);
  /// $XDG_DATA_HOME/<app>, falling back to ~/.local/share/<app>.
  static QString dataDir(const QString &appName);
  /// $XDG_CACHE_HOME/<app>, falling back to ~/.cache/<app>.
  static QString cacheDir(const QString &appName);

  static QString configPath(const QString &appName, const QString &fileName);
  static QString dataPath(const QString &appName, const QString &fileName);
  static QString cachePath(const QString &appName, const QString &fileName);

  /// Hostname of this machine, sanitized for use in file names. Never empty.
  static QString hostName();

  /// Per-machine configPath(): "<stem>_<hostname>.json", for state that must
  /// not be shared between machines through synchronized application settings.
  static QString hostConfigPath(const QString &appName, const QString &fileName);

  /// Parses `absolutePath`; empty when the file is missing or not an object.
  static QJsonObject read(const QString &absolutePath);

  /// Like read(), but reports a missing file, invalid JSON or a non-object root
  /// through `error` instead of silently returning an empty object.
  static QJsonObject readObject(const QString &absolutePath, QString *error = nullptr);

  /// Atomically writes `object` to `absolutePath`, creating parent dirs.
  static bool write(const QString &absolutePath, const QJsonObject &object,
                    QString *error = nullptr);

  /// Read-modify-write under a single lock. Creates missing files and preserves invalid ones.
  static bool update(const QString &absolutePath, const std::function<void(QJsonObject &)> &mutate);

  /// Like update(), but abandons the write when mutate returns false.
  static bool updateIf(const QString &absolutePath,
                       const std::function<bool(QJsonObject &)> &mutate);

  static constexpr auto kDataRevisionKey = "data_revision";

  /// Revision `object` declares; 0 when absent, INT_MAX when unreadable so a
  /// corrupt marker is never taken for an old file that is safe to overwrite.
  static int dataRevision(const QJsonObject &object);

  /// Overlays `mapped` on a synchronized document, keeping keys
  /// this build does not know and keys the caller left out (`mapped` carries
  /// only the fields it means to change). Stamps `revision` and refuses to
  /// write a file that declares a higher one; revision 0 opts out of both.
  static bool saveShared(const QString &absolutePath, const QJsonObject &mapped,
                         int revision);

  /// Applies one list edit to a current list: only entries the edit added or
  /// removed differ from `current`, so entries another writer added since
  /// `before` survive.
  static QStringList mergeListEdit(const QStringList &current, const QStringList &before,
                                   const QStringList &after);

  /// Array counterparts for files whose root is a JSON array (for example
  /// `marked_folders.json`). A missing or non-array file reads as empty.
  static QJsonArray readArray(const QString &absolutePath);
  static bool writeArray(const QString &absolutePath, const QJsonArray &array);
  /// Uses the same create-on-missing and error handling as update().
  static bool updateArray(const QString &absolutePath,
                          const std::function<void(QJsonArray &)> &mutate);
  /// As updateArray(), but leaves the file unchanged when `mutate` returns false.
  static bool updateArrayIf(const QString &absolutePath,
                            const std::function<bool(QJsonArray &)> &mutate);
};

}
