#include "schema_validator.h"
#include <common-qt/prelude.h>



namespace Prompter {
namespace {

QString typeName(const QJsonValue &value) {
  switch (value.type()) {
  case QJsonValue::Null:
    return QStringLiteral("null");
  case QJsonValue::Bool:
    return QStringLiteral("boolean");
  case QJsonValue::Double:
    return std::floor(value.toDouble()) == value.toDouble() ? QStringLiteral("integer")
                                                            : QStringLiteral("number");
  case QJsonValue::String:
    return QStringLiteral("string");
  case QJsonValue::Array:
    return QStringLiteral("array");
  case QJsonValue::Object:
    return QStringLiteral("object");
  case QJsonValue::Undefined:
    break;
  }
  return QStringLiteral("undefined");
}

bool isInteger(const QJsonValue &value) {
  return value.isDouble() && std::floor(value.toDouble()) == value.toDouble();
}

QString renderValue(const QJsonValue &value) {
  if (value.isString()) {
    return QStringLiteral("'%1'").arg(value.toString());
  }
  if (value.isBool()) {
    return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  }
  if (value.isDouble()) {
    return QString::number(value.toDouble());
  }
  return typeName(value);
}

QStringList validateValue(const QJsonValue &node, const QJsonObject &schema,
                          const QString &path) {
  if (schema.contains(QStringLiteral("anyOf"))) {
    bool matched = false;
    for (const QJsonValue &variant : schema.value(QStringLiteral("anyOf")).toArray()) {
      if (validateValue(node, variant.toObject(), path).isEmpty()) {
        matched = true;
        break;
      }
    }
    if (!matched) {
      return {QStringLiteral("%1: did not match any allowed variant").arg(path)};
    }
    return {};
  }

  QStringList errors;
  const QString type = schema.value(QStringLiteral("type")).toString();

  if (type == QStringLiteral("object")) {
    if (!node.isObject()) {
      return {QStringLiteral("%1: expected object, got %2").arg(path, typeName(node))};
    }
    const QJsonObject object = node.toObject();
    for (const QJsonValue &required : schema.value(QStringLiteral("required")).toArray()) {
      const QString key = required.toString();
      if (!object.contains(key)) {
        errors.append(
            QStringLiteral("%1: missing required property '%2'").arg(path, key));
      }
    }
    const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it) {
      if (object.contains(it.key())) {
        errors += validateValue(object.value(it.key()), it.value().toObject(),
                                QStringLiteral("%1.%2").arg(path, it.key()));
      }
    }
    if (schema.value(QStringLiteral("additionalProperties")).isBool() &&
        !schema.value(QStringLiteral("additionalProperties")).toBool()) {
      for (auto it = object.begin(); it != object.end(); ++it) {
        if (!properties.contains(it.key())) {
          errors.append(
              QStringLiteral("%1: unexpected property '%2'").arg(path, it.key()));
        }
      }
    }
  } else if (type == QStringLiteral("array")) {
    if (!node.isArray()) {
      return {QStringLiteral("%1: expected array, got %2").arg(path, typeName(node))};
    }
    const QJsonArray array = node.toArray();
    const int minimum = schema.value(QStringLiteral("minItems")).toInt(0);
    const QJsonValue maximumValue = schema.value(QStringLiteral("maxItems"));
    if (array.size() < minimum) {
      errors.append(
          QStringLiteral("%1: expected at least %2 item(s)").arg(path).arg(minimum));
    }
    if (!maximumValue.isUndefined() && array.size() > maximumValue.toInt()) {
      errors.append(QStringLiteral("%1: expected at most %2 item(s)")
                        .arg(path)
                        .arg(maximumValue.toInt()));
    }
    const QJsonObject itemSchema = schema.value(QStringLiteral("items")).toObject();
    if (!itemSchema.isEmpty()) {
      for (qsizetype index = 0; index < array.size(); ++index) {
        errors += validateValue(array.at(index), itemSchema,
                                QStringLiteral("%1[%2]").arg(path).arg(index));
      }
    }
  } else if (type == QStringLiteral("string")) {
    if (!node.isString()) {
      return {QStringLiteral("%1: expected string, got %2").arg(path, typeName(node))};
    }
    const QString text = node.toString();
    const QJsonArray allowed = schema.value(QStringLiteral("enum")).toArray();
    if (!allowed.isEmpty() && !allowed.contains(node)) {
      errors.append(QStringLiteral("%1: %2 not in allowed values").arg(path, renderValue(node)));
    }
    const int minimum = schema.value(QStringLiteral("minLength")).toInt(0);
    if (text.size() < minimum) {
      errors.append(QStringLiteral("%1: string is shorter than %2 characters")
                        .arg(path)
                        .arg(minimum));
    }
    const QJsonValue maximum = schema.value(QStringLiteral("maxLength"));
    if (!maximum.isUndefined() && text.size() > maximum.toInt()) {
      errors.append(QStringLiteral("%1: string exceeds %2 characters")
                        .arg(path)
                        .arg(maximum.toInt()));
    }
  } else if (type == QStringLiteral("boolean")) {
    if (!node.isBool()) {
      return {QStringLiteral("%1: expected boolean, got %2").arg(path, typeName(node))};
    }
  } else if (type == QStringLiteral("integer")) {
    if (!isInteger(node)) {
      return {QStringLiteral("%1: expected integer, got %2").arg(path, typeName(node))};
    }
    if (schema.contains(QStringLiteral("minimum")) &&
        node.toDouble() < schema.value(QStringLiteral("minimum")).toDouble()) {
      errors.append(QStringLiteral("%1: value must be >= %2")
                        .arg(path)
                        .arg(schema.value(QStringLiteral("minimum")).toDouble()));
    }
    if (schema.contains(QStringLiteral("maximum")) &&
        node.toDouble() > schema.value(QStringLiteral("maximum")).toDouble()) {
      errors.append(QStringLiteral("%1: value must be <= %2")
                        .arg(path)
                        .arg(schema.value(QStringLiteral("maximum")).toDouble()));
    }
  } else if (type == QStringLiteral("number")) {
    if (!node.isDouble()) {
      return {QStringLiteral("%1: expected number, got %2").arg(path, typeName(node))};
    }
  }

  const QJsonArray allowed = schema.value(QStringLiteral("enum")).toArray();
  if (!allowed.isEmpty() && type != QStringLiteral("string") &&
      !allowed.contains(node)) {
    errors.append(QStringLiteral("%1: value not in allowed values").arg(path));
  }
  return errors;
}

} // namespace

QStringList validateAgainstSchema(const QJsonObject &plan,
                                  const QJsonObject &schema) {
  return validateValue(QJsonValue(plan), schema, QStringLiteral("$"));
}

} // namespace Prompter
