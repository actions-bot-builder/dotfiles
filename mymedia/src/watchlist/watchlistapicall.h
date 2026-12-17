#pragma once

#include "watchlist/watchlistgateway.h"

#include "OAIDefaultApi.h"
#include "OAIHttpRequest.h"

#include <QPointer>

#include <type_traits>
#include <utility>

namespace WatchlistApiCall {

namespace detail {

template <typename OnSuccess, typename... Model>
void deliver(OnSuccess &onSuccess, const ApiCallResult &result, Model &...models) {
  if constexpr (std::is_invocable_v<OnSuccess &, const ApiCallResult &, Model &...>) {
    onSuccess(result, models...);
  } else {
    onSuccess(result);
  }
}

}
/// Runs a generated-client operation and delivers its result while `context` lives.
/// `operation` is only a diagnostics label; the member pointers select the request.
/// Use the callback owner's QObject as `context` so destruction disconnects its handlers.
template <typename... Model, typename Invoke, typename OnSuccess, typename OnFailure>
void call(QObject *context, WatchlistGateway &gateway, const QString &operation,
          void (OpenAPI::OAIDefaultApi::*success)(OpenAPI::OAIHttpRequestWorker *, Model...),
          void (OpenAPI::OAIDefaultApi::*failure)(OpenAPI::OAIHttpRequestWorker *,
                                                  QNetworkReply::NetworkError, const QString &),
          Invoke invoke, OnSuccess onSuccess, OnFailure onFailure, int timeoutMs = 5000) {
  if (!context) {
    return;
  }
  const QPointer<WatchlistGateway> gatewayGuard(&gateway);
  OpenAPI::OAIDefaultApi *api = gateway.makeApi(timeoutMs);
  gateway.callStarted(operation);

  QObject::connect(api, success, context,
                   [gatewayGuard, api, operation, onSuccess,
                    onFailure](OpenAPI::OAIHttpRequestWorker *worker, Model... models) mutable {
                     const ApiCallResult result = ApiCallResult::fromWorker(worker);
                     api->deleteLater();
                     WatchlistGateway *gw = gatewayGuard.data();
                     if (!gw) {
                       return;
                     }
                     gw->callFinished(operation);
                     if (result.failed()) {
                       gw->reportFailure(operation, result);
                       onFailure(result);
                       return;
                     }
                     gw->reachabilityChanged(true);
                     detail::deliver(onSuccess, result, models...);
                   });

  QObject::connect(api, failure, context,
                   [gatewayGuard, api, operation, onFailure](OpenAPI::OAIHttpRequestWorker *worker,
                                                             QNetworkReply::NetworkError,
                                                             const QString &) {
                     const ApiCallResult result = ApiCallResult::fromWorker(worker);
                     api->deleteLater();
                     WatchlistGateway *gw = gatewayGuard.data();
                     if (!gw) {
                       return;
                     }
                     gw->callFinished(operation);
                     gw->reportFailure(operation, result);
                     onFailure(result);
                   });

  invoke(api);
}

template <typename... Model, typename Invoke, typename OnSuccess>
void call(QObject *context, WatchlistGateway &gateway, const QString &operation,
          void (OpenAPI::OAIDefaultApi::*success)(OpenAPI::OAIHttpRequestWorker *, Model...),
          void (OpenAPI::OAIDefaultApi::*failure)(OpenAPI::OAIHttpRequestWorker *,
                                                  QNetworkReply::NetworkError, const QString &),
          Invoke invoke, OnSuccess onSuccess) {
  call(context, gateway, operation, success, failure, std::move(invoke), std::move(onSuccess),
       [](const ApiCallResult &) {});
}

}
