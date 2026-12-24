#pragma once

#include <common-qt/chromium_bookmarks.h>

#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>

// Bookmark bridge action, status and result types.

namespace BookmarkBridge {

enum class Action { Create, Delete };

enum class Status {
  Pending,
  Applying,
  Applied,
  AppliedMissing,
  NotFound,
  RetryableFailure,
  PermanentFailure,
  Conflict,
  ProfileMismatch,
  OutcomeUnknown,
  NeedsReview,
  Cancelled
};

/// A durable request bound to one Chrome profile. Delete carries the complete
/// observed bookmark identity; URL alone is never a mutation target.
struct Operation {
  QString operationId;
  QString profileId;
  Action action = Action::Create;
  QString bookmarkId;
  QString parentId;
  QString url;
  QString title;
  qint64 expectedDateAddedMs = 0;
  QJsonObject futureFields;

  friend bool operator==(const Operation &, const Operation &) = default;

  QJsonObject toJson() const;
  static std::optional<Operation> fromJson(const QJsonObject &json, QString *error = nullptr,
                                           bool allowMissingProfile = false,
                                           bool allowLegacyPayload = false,
                                           bool preserveFutureFields = false);
  bool isValid(QString *error = nullptr, bool allowMissingProfile = false,
               bool allowLegacyCreateIdentity = false) const;
};

/// One operation result from Chrome. Request/profile/session correlation is
/// carried by the enclosing response in BookmarkBridgeClient.
struct Result {
  QString operationId;
  QString profileId;
  Status status = Status::PermanentFailure;
  CommonUi::BookmarkItem bookmark;
  QString error;

  static std::optional<Result> fromJson(const QJsonObject &json, QString *error = nullptr);
};

QString actionName(Action action);
QString statusName(Status status);
std::optional<Status> statusFromName(const QString &name);

/// Decodes one Chrome bookmark payload. `profileId` overrides the object's own
/// profile_id when the enclosing bridge message carries it separately.
CommonUi::BookmarkItem bookmarkItemFromJson(const QJsonObject &object,
                                            const QString &profileId = QString());
/// Validates the bookmark payload's identity, timestamps and metadata.
/// `requireProfile` is false for bridge responses whose profile lives on the
/// enclosing result.
bool bookmarkObjectIsValid(const QJsonObject &object, QString *error = nullptr,
                           bool requireProfile = true);

} // namespace BookmarkBridge
