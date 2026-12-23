#pragma once

#include "gen/watchlistapiclient.h"
#include "watchlist/watchlistgateway.h"

#include <QPointer>

#include <functional>
#include <utility>

// Shared request runner and callback wrapper for watchlist API calls.

namespace WatchlistApiCall {

/// Runs a generated request and delivers its result while `context` lives.
/// Use the callback owner's QObject as `context` so destruction cancels its
/// handlers. The transport settles on the gateway either way.
inline void call(QObject *context, WatchlistGateway &gateway,
                 const WatchlistApi::Request &request,
                 std::function<void(const ApiCallResult &)> onSuccess,
                 std::function<void(const ApiCallResult &)> onFailure,
                 int timeoutMs = 5000, bool interactive = false,
                 bool reportFailure = true) {
  if (!context) {
    return;
  }
  const QPointer<QObject> contextGuard(context);
  const QPointer<WatchlistGateway> gatewayGuard(&gateway);
  const QString operation = request.operation;
  const QString method = request.method;
  gateway.send(request, timeoutMs, interactive,
               [contextGuard, gatewayGuard, operation, method, reportFailure,
                onSuccess = std::move(onSuccess),
                onFailure = std::move(onFailure)](const ApiCallResult &result) mutable {
                 WatchlistGateway *gw = gatewayGuard.data();
                 if (!gw) {
                   return;
                 }
                 gw->callFinished(operation, method);
                 if (result.failed()) {
                   if (reportFailure && !result.localWriteBlocked) {
                     gw->reportFailure(operation, result);
                   }
                   if (contextGuard && onFailure) {
                     onFailure(result);
                   }
                   return;
                 }
                 gw->reachabilityChanged(true);
                 if (contextGuard && onSuccess) {
                   onSuccess(result);
                 }
               });
}

template <typename OnSuccess>
inline void call(QObject *context, WatchlistGateway &gateway,
                 const WatchlistApi::Request &request, OnSuccess onSuccess,
                 int timeoutMs = 5000, bool interactive = false) {
  call(context, gateway, request, std::move(onSuccess),
       [](const ApiCallResult &) {}, timeoutMs, interactive);
}

} // namespace WatchlistApiCall
