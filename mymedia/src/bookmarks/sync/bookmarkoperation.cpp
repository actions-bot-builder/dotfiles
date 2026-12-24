#include "bookmarks/sync/bookmarkoperation.h"

#include <QJsonValue>
#include <QSet>
#include <QUrl>

#include <cmath>

namespace BookmarkBridge {

namespace {

qint64 timestamp(const QJsonValue &value, bool *ok) {
  *ok = false;
  if (!value.isDouble())
    return 0;
  const double number = value.toDouble();
  if (!std::isfinite(number) || number < 0 || number > 9.0e15 || std::floor(number) != number)
    return 0;
  *ok = true;
  return static_cast<qint64>(number);
}

QString stringField(const QJsonObject &object, const QString &key, bool *present = nullptr) {
  const QJsonValue value = object.value(key);
  if (present)
    *present = value.isString();
  return value.toString();
}

} // namespace

QString actionName(Action action) {
  return action == Action::Create ? QStringLiteral("create") : QStringLiteral("delete");
}

QString statusName(Status status) {
  switch (status) {
  case Status::Pending:
    return QStringLiteral("pending");
  case Status::Applying:
    return QStringLiteral("applying");
  case Status::Applied:
    return QStringLiteral("applied");
  case Status::AppliedMissing:
    return QStringLiteral("applied_missing");
  case Status::NotFound:
    return QStringLiteral("not_found");
  case Status::RetryableFailure:
    return QStringLiteral("retryable_failure");
  case Status::PermanentFailure:
    return QStringLiteral("permanent_failure");
  case Status::Conflict:
    return QStringLiteral("conflict");
  case Status::ProfileMismatch:
    return QStringLiteral("profile_mismatch");
  case Status::OutcomeUnknown:
    return QStringLiteral("outcome_unknown");
  case Status::NeedsReview:
    return QStringLiteral("needs_review");
  case Status::Cancelled:
    return QStringLiteral("cancelled");
  }
  return QStringLiteral("permanent_failure");
}

std::optional<Status> statusFromName(const QString &name) {
  if (name == QLatin1String("pending"))
    return Status::Pending;
  if (name == QLatin1String("applying"))
    return Status::Applying;
  if (name == QLatin1String("applied"))
    return Status::Applied;
  if (name == QLatin1String("applied_missing"))
    return Status::AppliedMissing;
  if (name == QLatin1String("not_found"))
    return Status::NotFound;
  if (name == QLatin1String("retryable_failure"))
    return Status::RetryableFailure;
  if (name == QLatin1String("permanent_failure") || name == QLatin1String("failed"))
    return Status::PermanentFailure;
  if (name == QLatin1String("conflict"))
    return Status::Conflict;
  if (name == QLatin1String("profile_mismatch"))
    return Status::ProfileMismatch;
  if (name == QLatin1String("outcome_unknown"))
    return Status::OutcomeUnknown;
  if (name == QLatin1String("needs_review"))
    return Status::NeedsReview;
  if (name == QLatin1String("cancelled"))
    return Status::Cancelled;
  return std::nullopt;
}

bool Operation::isValid(QString *error, bool allowMissingProfile,
                        bool allowLegacyCreateIdentity) const {
  const auto fail = [error](const QString &message) {
    if (error)
      *error = message;
    return false;
  };
  if (operationId.isEmpty() || operationId.size() > 128)
    return fail(QStringLiteral("Operation ID is missing or too long."));
  if ((!allowMissingProfile && profileId.isEmpty()) || profileId.size() > 128)
    return fail(QStringLiteral("Chrome profile identity is missing."));
  if (action == Action::Create) {
    const QUrl parsed(url, QUrl::StrictMode);
    if (url.isEmpty() || !parsed.isValid() || parsed.scheme().isEmpty())
      return fail(QStringLiteral("Create requires an absolute URL."));
    if (!allowLegacyCreateIdentity &&
        (!bookmarkId.isEmpty() || !parentId.isEmpty() || expectedDateAddedMs != 0))
      return fail(QStringLiteral("Create cannot contain a bookmark instance identity."));
    return true;
  }
  const QUrl parsed(url, QUrl::StrictMode);
  if (bookmarkId.isEmpty() || parentId.isEmpty() || url.isEmpty() || !parsed.isValid() ||
      parsed.scheme().isEmpty() || expectedDateAddedMs <= 0)
    return fail(QStringLiteral("Delete requires the complete Chrome bookmark identity."));
  return true;
}

QJsonObject Operation::toJson() const {
  QJsonObject json = futureFields;
  json.insert(QStringLiteral("operation_id"), operationId);
  json.insert(QStringLiteral("profile_id"), profileId);
  json.insert(QStringLiteral("action"), actionName(action));
  if (!bookmarkId.isEmpty())
    json.insert(QStringLiteral("bookmark_id"), bookmarkId);
  if (!parentId.isEmpty())
    json.insert(QStringLiteral("parent_id"), parentId);
  if (!url.isEmpty())
    json.insert(QStringLiteral("url"), url);
  if (!title.isEmpty() || action == Action::Delete)
    json.insert(QStringLiteral("title"), title);
  if (expectedDateAddedMs > 0)
    json.insert(QStringLiteral("expected_date_added_ms"),
                static_cast<double>(expectedDateAddedMs));
  return json;
}

std::optional<Operation> Operation::fromJson(const QJsonObject &json, QString *error,
                                             bool allowMissingProfile,
                                             bool allowLegacyPayload,
                                             bool preserveFutureFields) {
  const auto fail = [error](const QString &message) -> std::optional<Operation> {
    if (error)
      *error = message;
    return std::nullopt;
  };
  if (error)
    error->clear();

  static const QSet<QString> allowedFields{
      QStringLiteral("operation_id"), QStringLiteral("profile_id"), QStringLiteral("action"),
      QStringLiteral("bookmark_id"), QStringLiteral("parent_id"), QStringLiteral("url"),
      QStringLiteral("title"), QStringLiteral("expected_date_added_ms")};
  QJsonObject futureFields;
  for (auto it = json.cbegin(); it != json.cend(); ++it) {
    if (!allowedFields.contains(it.key()) && !preserveFutureFields)
      return fail(QStringLiteral("Unknown bookmark operation field '%1'.").arg(it.key()));
    if (!allowedFields.contains(it.key()))
      futureFields.insert(it.key(), it.value());
  }

  for (const QString &field : {QStringLiteral("operation_id"), QStringLiteral("profile_id"),
                               QStringLiteral("action"), QStringLiteral("bookmark_id"),
                               QStringLiteral("parent_id"), QStringLiteral("url"),
                               QStringLiteral("title")}) {
    if (json.contains(field) && !json.value(field).isString())
      return fail(QStringLiteral("Operation field '%1' must be a string.").arg(field));
  }

  bool operationIdPresent = false;
  bool profileIdPresent = false;
  bool actionPresent = false;
  Operation operation;
  operation.futureFields = futureFields;
  operation.operationId = stringField(json, QStringLiteral("operation_id"), &operationIdPresent);
  operation.profileId = stringField(json, QStringLiteral("profile_id"), &profileIdPresent);
  const QString action = stringField(json, QStringLiteral("action"), &actionPresent);
  if (!operationIdPresent || !actionPresent)
    return fail(QStringLiteral("Operation ID or action is missing or has the wrong type."));
  if (action == QLatin1String("create"))
    operation.action = Action::Create;
  else if (action == QLatin1String("delete"))
    operation.action = Action::Delete;
  else
    return fail(QStringLiteral("Unknown bookmark operation action."));
  if (!profileIdPresent && !allowMissingProfile)
    return fail(QStringLiteral("Chrome profile identity is missing."));

  operation.bookmarkId = stringField(json, QStringLiteral("bookmark_id"));
  operation.parentId = stringField(json, QStringLiteral("parent_id"));
  operation.url = stringField(json, QStringLiteral("url"));
  bool titlePresent = false;
  operation.title = stringField(json, QStringLiteral("title"), &titlePresent);
  if (operation.action == Action::Delete && !titlePresent && !allowLegacyPayload)
    return fail(QStringLiteral("Delete title is missing or has the wrong type."));
  if (json.contains(QStringLiteral("expected_date_added_ms"))) {
    bool ok = false;
    operation.expectedDateAddedMs = timestamp(json.value(QStringLiteral("expected_date_added_ms")),
                                              &ok);
    if (!ok)
      return fail(QStringLiteral("Creation timestamp is invalid."));
  }
  QString validationError;
  if (!operation.isValid(&validationError, allowMissingProfile, allowLegacyPayload))
    return fail(validationError);
  return operation;
}

CommonUi::BookmarkItem bookmarkItemFromJson(const QJsonObject &object, const QString &profileId) {
  CommonUi::BookmarkItem bookmark;
  bookmark.id = object.value(QStringLiteral("id")).toString();
  bookmark.parentId = object.value(QStringLiteral("parent_id")).toString();
  bookmark.profileId = profileId.isEmpty() ? object.value(QStringLiteral("profile_id")).toString()
                                           : profileId;
  bookmark.title = object.value(QStringLiteral("title")).toString();
  bookmark.url = object.value(QStringLiteral("url")).toString();
  bookmark.folderPath = object.value(QStringLiteral("folder_path")).toString();
  bookmark.titleLower = bookmark.title.toCaseFolded();
  bookmark.urlLower = bookmark.url.toCaseFolded();
  bookmark.folderLower = bookmark.folderPath.toCaseFolded();
  bookmark.dateAdded =
      static_cast<qint64>(object.value(QStringLiteral("date_added_ms")).toDouble());
  bookmark.dateLastUsed =
      static_cast<qint64>(object.value(QStringLiteral("date_last_used_ms")).toDouble());
  const QJsonValue syncing = object.value(QStringLiteral("syncing"));
  bookmark.syncingKnown = syncing.isBool();
  bookmark.syncing = syncing.toBool();
  const QJsonValue unmodifiable = object.value(QStringLiteral("unmodifiable"));
  const QJsonValue unmodifiableKnown = object.value(QStringLiteral("unmodifiable_known"));
  bookmark.unmodifiableKnown = unmodifiableKnown.isBool()
                                   ? unmodifiableKnown.toBool()
                                   : (unmodifiable.isString() || unmodifiable.isBool());
  bookmark.unmodifiable = unmodifiable.toString() == QLatin1String("managed") ||
                          (unmodifiable.isBool() && unmodifiable.toBool());
  bookmark.folderType = object.value(QStringLiteral("folder_type")).toString();
  return bookmark;
}

bool bookmarkObjectIsValid(const QJsonObject &object, QString *error, bool requireProfile) {
  const auto fail = [error](const QString &message) {
    if (error)
      *error = message;
    return false;
  };
  for (const QString &field : {QStringLiteral("id"), QStringLiteral("parent_id"),
                               QStringLiteral("profile_id"), QStringLiteral("title"),
                               QStringLiteral("url"), QStringLiteral("folder_path"),
                               QStringLiteral("folder_type")}) {
    if (object.contains(field) && !object.value(field).isString()) {
      return fail(QStringLiteral("Bookmark field '%1' must be a string.").arg(field));
    }
  }
  if (object.value(QStringLiteral("id")).toString().isEmpty() ||
      object.value(QStringLiteral("parent_id")).toString().isEmpty() ||
      (requireProfile && object.value(QStringLiteral("profile_id")).toString().isEmpty()) ||
      object.value(QStringLiteral("url")).toString().isEmpty()) {
    return fail(QStringLiteral("Bookmark is missing its Chrome identity."));
  }
  for (const QString &field : {QStringLiteral("date_added_ms"),
                               QStringLiteral("date_last_used_ms")}) {
    if (object.contains(field)) {
      bool ok = false;
      timestamp(object.value(field), &ok);
      if (!ok) {
        return fail(QStringLiteral("Bookmark timestamp '%1' is invalid.").arg(field));
      }
    }
  }
  for (const QString &field : {QStringLiteral("syncing"), QStringLiteral("unmodifiable")}) {
    const QJsonValue value = object.value(field);
    if (!value.isUndefined() && !value.isNull() && !value.isBool() && !value.isString()) {
      return fail(QStringLiteral("Bookmark metadata '%1' is invalid.").arg(field));
    }
  }
  if (object.contains(QStringLiteral("unmodifiable_known")) &&
      !object.value(QStringLiteral("unmodifiable_known")).isBool()) {
    return fail(QStringLiteral("Bookmark modification metadata is invalid."));
  }
  return true;
}

std::optional<Result> Result::fromJson(const QJsonObject &json, QString *error) {
  const auto fail = [error](const QString &message) -> std::optional<Result> {
    if (error)
      *error = message;
    return std::nullopt;
  };
  if (error)
    error->clear();
  Result result;
  if (json.contains(QStringLiteral("error")) && !json.value(QStringLiteral("error")).isString())
    return fail(QStringLiteral("Bookmark result error must be a string."));
  if (json.contains(QStringLiteral("bookmark")) &&
      !json.value(QStringLiteral("bookmark")).isNull() &&
      !json.value(QStringLiteral("bookmark")).isObject())
    return fail(QStringLiteral("Bookmark result payload must be an object."));
  bool idOk = false;
  bool profileOk = false;
  bool statusOk = false;
  result.operationId = stringField(json, QStringLiteral("operation_id"), &idOk);
  result.profileId = stringField(json, QStringLiteral("profile_id"), &profileOk);
  const QString status = stringField(json, QStringLiteral("status"), &statusOk);
  const auto parsedStatus = statusFromName(status);
  if (!idOk || result.operationId.isEmpty() || !profileOk || result.profileId.isEmpty() ||
      !statusOk || !parsedStatus)
    return fail(QStringLiteral("Bookmark result identity or status is invalid."));
  result.status = *parsedStatus;
  result.error = json.value(QStringLiteral("error")).toString();

  const QJsonObject bookmark = json.value(QStringLiteral("bookmark")).toObject();
  if (!bookmark.isEmpty()) {
    QString bookmarkError;
    if (!bookmarkObjectIsValid(bookmark, &bookmarkError, false))
      return fail(QStringLiteral("Bookmark result is invalid: %1").arg(bookmarkError));
    result.bookmark = bookmarkItemFromJson(bookmark, result.profileId);
  }
  return result;
}

} // namespace BookmarkBridge
