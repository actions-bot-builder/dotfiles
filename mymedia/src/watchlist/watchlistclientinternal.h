#pragma once

#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistgateway.h"

#include <QJsonDocument>
#include <QPointer>

#include <functional>

namespace WatchlistClientInternal {

using MutationDone = std::function<void(const ApiCallResult &)>;

/// A definitive refusal (4xx) is final, unlike an unreachable daemon; callers
/// must not keep a deferred edit for it.
inline bool isRefusalStatus(int httpStatus) {
  return httpStatus >= 400 && httpStatus < 500 && httpStatus != 408 && httpStatus != 429;
}

/// Rejects a wrong-shaped or empty body instead of applying it as an empty snapshot.
inline bool isJsonArrayBody(const ApiCallResult &result) {
  return !result.malformedJson() && result.parsedJson().isArray();
}

/// Rejects an object-less body so a default model cannot replace a cached record.
inline bool isJsonObjectBody(const ApiCallResult &result) {
  return !result.malformedJson() && result.parsedJson().isObject();
}

/// Builds the send half of a Mutation from a generated operation. The typed
/// response model is dropped here: a mutation only needs to know whether the
/// daemon accepted the change, and re-reads state from listItems afterwards.
template <typename... Model, typename Invoke>
std::function<void(MutationDone)>
sendVia(QObject *context, WatchlistGateway &gateway, const QString &operation,
        void (OpenAPI::OAIDefaultApi::*success)(OpenAPI::OAIHttpRequestWorker *, Model...),
        void (OpenAPI::OAIDefaultApi::*failure)(OpenAPI::OAIHttpRequestWorker *,
                                                QNetworkReply::NetworkError, const QString &),
        Invoke invoke) {
  // The returned task outlives this call, so neither the receiver nor the
  // gateway may be captured raw: both are owned by the client and can be torn
  // down while a queued mutation is still waiting to run.
  const QPointer<QObject> contextGuard(context);
  const QPointer<WatchlistGateway> gatewayGuard(&gateway);
  return [contextGuard, gatewayGuard, operation, success, failure, invoke](MutationDone done) {
    if (!contextGuard || !gatewayGuard) {
      // Settle the mutation rather than leave its owner waiting forever.
      done(ApiCallResult());
      return;
    }
    // Both outcomes must settle the mutation: a refused or unreachable change
    // still needs its cached fallback and its completion callback.
    WatchlistApiCall::call(
        contextGuard.data(), *gatewayGuard, operation, success, failure, invoke,
        [done](const ApiCallResult &result) { done(result); },
        [done](const ApiCallResult &result) { done(result); });
  };
}

}