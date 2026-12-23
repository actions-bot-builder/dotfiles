#pragma once

#include <common-qt/qt_queued_callable.h>

#include <QFutureWatcher>
#include <QObject>
#include <QPromise>
#include <QRunnable>
#include <QString>
#include <QThreadPool>

#include <exception>
#include <functional>
#include <memory>
#include <utility>
#include <variant>

namespace CommonUi {

template <typename ResultType, typename ProgressType = std::monostate>
class AsyncTask {
public:
  using ProgressCallback = std::function<void(ProgressType)>;
  using Work = std::function<ResultType(const ProgressCallback &)>;
  using SuccessCallback = std::function<void(ResultType)>;
  using ErrorCallback = std::function<void(const QString &)>;

  static void run(QObject *receiver, Work work, SuccessCallback onSuccess,
                  ErrorCallback onError = {},
                  std::function<void(ProgressType)> onProgress = {}) {
    if (!receiver || !work) {
      return;
    }

    // The watcher lives on the receiver's thread and disconnects from the
    // future when the receiver dies. The worker never posts to a QObject that
    // can be destroyed between checking a QPointer and posting the event.
    using Update = std::variant<ProgressType, ResultType, QString>;
    using SharedUpdate = std::shared_ptr<Update>;
    auto promise = std::make_shared<QPromise<SharedUpdate>>();
    auto *watcher = new QFutureWatcher<SharedUpdate>(receiver);
    QObject::connect(watcher, &QFutureWatcher<SharedUpdate>::resultReadyAt,
                     receiver,
                     [watcher, onSuccess = std::move(onSuccess),
                      onError = std::move(onError), onProgress](int index) {
                       const auto update = watcher->resultAt(index);
                       switch (update->index()) {
                       case 0:
                         onProgress(std::move(std::get<0>(*update)));
                         break;
                       case 1:
                         if (onSuccess) {
                           onSuccess(std::move(std::get<1>(*update)));
                         }
                         break;
                       case 2:
                         if (onError) {
                           onError(std::get<2>(*update));
                         }
                         break;
                       }
                     });
    QObject::connect(watcher, &QFutureWatcher<SharedUpdate>::finished, watcher,
                     &QObject::deleteLater);
    watcher->setFuture(promise->future());

    auto run = [promise = std::move(promise), work = std::move(work),
                reportsProgress = static_cast<bool>(onProgress)]() {
      promise->start();
      const ProgressCallback reportProgress = [promise, reportsProgress](
                                                  ProgressType progress) {
        if (reportsProgress) {
          promise->addResult(std::make_shared<Update>(std::in_place_index<0>,
                                                      std::move(progress)));
        }
      };
      try {
        promise->addResult(std::make_shared<Update>(std::in_place_index<1>,
                                                    work(reportProgress)));
      } catch (const std::exception &error) {
        promise->addResult(std::make_shared<Update>(
            std::in_place_index<2>, QString::fromUtf8(error.what())));
      } catch (...) {
        promise->addResult(std::make_shared<Update>(
            std::in_place_index<2>,
            QStringLiteral("Unknown background task failure")));
      }
      promise->finish();
    };
    QThreadPool::globalInstance()->start(
        QRunnable::create(detail::QtQueuedCallable{std::move(run)}));
  }
};

}