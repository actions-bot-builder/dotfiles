#pragma once

#include <common-qt/json_store.h>

#include <QFileInfo>
#include <QJsonObject>
#include <QString>

namespace CommonUi {

namespace detail {

/// A config opts into revision guarding with `static constexpr int kDataRevision`.
template <typename T, typename = void> struct DataRevision : std::integral_constant<int, 0> {};
template <typename T>
struct DataRevision<T, std::void_t<decltype(T::kDataRevision)>>
    : std::integral_constant<int, static_cast<int>(T::kDataRevision)> {};

} // namespace detail

/// Config base for structs that declare `jsonFields()`. Loading overlays the
/// stored keys on defaults, then calls `afterLoad()`. Saving patches only the
/// fields that changed since the document was loaded, so a dialog opened before
/// another process edited a different field does not roll that edit back. An
/// empty patch still goes through JsonStore::saveShared, which keeps unknown
/// keys and refuses a document that declares a newer data revision.
template <typename Derived> class AppConfigBase {
public:
  static Derived loadFrom(const QString &absolutePath, QString *error = nullptr) {
    Derived value = Derived::defaults();
    const QJsonObject root = JsonStore::readObject(absolutePath, error);
    if (!root.isEmpty()) {
      JsonMapping::readInto(root, value, Derived::jsonFields());
    }
    value.afterLoad();
    if (!root.isEmpty()) {
      // Missing documents keep an empty baseline so the first save writes every
      // mapped field, preserving create-on-first-load behavior.
      value.m_savedState = value.toJson();
    }
    return value;
  }

  bool saveTo(const QString &absolutePath) const {
    Derived &self = const_cast<Derived &>(static_cast<const Derived &>(*this));
    const QJsonObject mapped = self.toJson();
    QJsonObject changed;
    const bool documentExists = QFileInfo::exists(absolutePath);
    for (auto it = mapped.constBegin(); it != mapped.constEnd(); ++it) {
      if (!documentExists || self.m_savedState.value(it.key()) != it.value()) {
        changed.insert(it.key(), it.value());
      }
    }
    if (!JsonStore::saveShared(absolutePath, changed,
                               detail::DataRevision<Derived>::value)) {
      return false;
    }
    self.m_savedState = mapped;
    return true;
  }

protected:
  static Derived defaults() { return Derived{}; }
  void afterLoad() {}

  QJsonObject toJson() const {
    return JsonMapping::toObject(static_cast<const Derived &>(*this), Derived::jsonFields());
  }

private:
  /// Mapped document as last loaded or committed; empty before either, which
  /// makes the first save write every field.
  mutable QJsonObject m_savedState;
};

}
