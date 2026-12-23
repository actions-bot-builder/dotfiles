#pragma once

#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistgateway.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QList>
#include <QPointer>

#include <functional>
#include <utility>

// Internal request and mutation structures for WatchlistClient.

namespace WatchlistClientInternal {

using MutationDone = std::function<void(const ApiCallResult &)>;

/// A definitive refusal (4xx) is final, unlike an unreachable daemon; callers
/// must not keep a deferred edit for it. 426 (Upgrade Required) indicates a
/// contract mismatch, so queued edits stay durable until the client is updated.
inline bool isRefusalStatus(int httpStatus) {
  return httpStatus >= 400 && httpStatus < 500 && httpStatus != 408 &&
         httpStatus != 426 && httpStatus != 429;
}

/// Rejects a wrong-shaped or empty body instead of applying it as an empty snapshot.
inline bool isJsonArrayBody(const ApiCallResult &result) {
  return !result.malformedJson() && result.parsedJson().isArray();
}

/// Rejects an object-less body so a default model cannot replace a cached record.
inline bool isJsonObjectBody(const ApiCallResult &result) {
  return !result.malformedJson() && result.parsedJson().isObject();
}

/// Builds the send half of a Mutation from a generated operation. The response
/// body is dropped here: a mutation only needs to know whether the daemon
/// accepted the change, and re-reads state from listItems afterwards.
inline std::function<void(MutationDone)>
sendVia(QObject *context, WatchlistGateway &gateway,
        const WatchlistApi::Request &request) {
  // The returned task outlives this call, so neither the receiver nor the
  // gateway may be captured raw: both are owned by the client and can be torn
  // down while a queued mutation is still waiting to run.
  const QPointer<QObject> contextGuard(context);
  const QPointer<WatchlistGateway> gatewayGuard(&gateway);
  return [contextGuard, gatewayGuard, request](MutationDone done) {
    if (!contextGuard || !gatewayGuard) {
      // Settle the mutation rather than leave its owner waiting forever.
      done(ApiCallResult());
      return;
    }
    // Both outcomes must settle the mutation: a refused or unreachable change
    // still needs its cached fallback and its completion callback.
    WatchlistApiCall::call(
        contextGuard.data(), *gatewayGuard, request,
        [done](const ApiCallResult &result) { done(result); },
        [done](const ApiCallResult &result) { done(result); });
  };
}

/// Converts every object in a successful array response.
template <typename T, typename Convert>
QList<T> parseApiList(const ApiCallResult &result, Convert convert) {
  const QJsonArray array = result.parsedJson().array();
  QList<T> values;
  values.reserve(array.size());
  for (const QJsonValue &value : array) {
    values.append(convert(value.toObject()));
  }
  return values;
}

/// Builds the failure half of an API wrapper that only reports a default value
/// to its optional caller.
template <typename Callback, typename... Args>
std::function<void(const ApiCallResult &)> failReply(Callback callback, Args... args) {
  return [callback = std::move(callback), args...](const ApiCallResult &) {
    if (callback) {
      callback(false, args...);
    }
  };
}

}