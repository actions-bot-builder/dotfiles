#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <common-qt/api_error.h>
#include <QElapsedTimer>
#include <QHash>
#include <QJsonDocument>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QSharedPointer>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>

#include <functional>

namespace CommonUi {
class RestClient;
}

/// QML-facing asynchronous JSON client backed by CommonUi::RestClient.
///
/// Request callbacks are scoped to this object's lifetime. Shutdown waits use
/// PendingNetworkTracker without blocking the QML event loop.
class NativeRestClient : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeRestClient)
    Q_PROPERTY(QUrl baseUrl READ baseUrl WRITE setBaseUrl NOTIFY baseUrlChanged)
    Q_PROPERTY(int timeoutMs READ timeoutMs WRITE setTimeoutMs NOTIFY timeoutMsChanged)
    Q_PROPERTY(QVariantMap defaultHeaders READ defaultHeaders WRITE setDefaultHeaders NOTIFY defaultHeadersChanged)
    Q_PROPERTY(QString networkLogSource READ networkLogSource WRITE setNetworkLogSource NOTIFY networkLogSourceChanged)
    Q_PROPERTY(int pendingRequestCount READ pendingRequestCount NOTIFY pendingRequestCountChanged)
    Q_PROPERTY(bool hasPendingRequests READ hasPendingRequests NOTIFY pendingRequestCountChanged)

public:
    explicit NativeRestClient(QObject *parent = nullptr);
    ~NativeRestClient() override;

    QUrl baseUrl() const;
    void setBaseUrl(const QUrl &baseUrl);

    int timeoutMs() const;
    void setTimeoutMs(int timeoutMs);

    QVariantMap defaultHeaders() const;
    void setDefaultHeaders(const QVariantMap &headers);

    QString networkLogSource() const;
    void setNetworkLogSource(const QString &source);

    int pendingRequestCount() const;
    bool hasPendingRequests() const;

    Q_INVOKABLE int getJson(const QString &path, const QVariantMap &query = {});
    Q_INVOKABLE int postJson(const QString &path, const QVariantMap &body);
    Q_INVOKABLE int postGraphql(const QString &path, const QString &query,
                                const QVariantMap &variables = {});

    /// Returns the process-wide tracker state at the time of this call.
    Q_INVOKABLE bool hasTrackedPendingRequests() const;

    /// Waits asynchronously for all registered managers to drain. The signal
    /// reports false when timeoutMs expires while a tracked request is active.
    Q_INVOKABLE int waitForTrackedRequests(int timeoutMs = 5000);

signals:
    void baseUrlChanged();
    void timeoutMsChanged();
    void defaultHeadersChanged();
    void networkLogSourceChanged();
    void pendingRequestCountChanged();

    /// response is a QVariantMap for JSON objects or QVariantList for arrays.
    /// errorInfo is empty on success; on failure it contains ApiErrorInfo fields.
    void requestFinished(int requestId, bool success, const QVariant &response,
                         const QVariantMap &errorInfo);

    /// Emitted by waitForTrackedRequests() without blocking the GUI thread.
    void trackedRequestsWaitFinished(int waitId, bool completed);

private:
    using JsonCallback = std::function<void(bool, const QJsonDocument &,
                                            const CommonUi::ApiErrorInfo &)>;
    using RequestStarter = std::function<void(JsonCallback)>;

    struct WaitState {
        QPointer<QTimer> timer;
        QElapsedTimer elapsed;
        int timeoutMs = 0;
    };

    int startRequest(RequestStarter starter);
    void finishRequest(int requestId, bool success, const QJsonDocument &document,
                       const CommonUi::ApiErrorInfo &error);
    void pollTrackedWait(int waitId);
    int nextRequestId();
    int nextWaitId();

    CommonUi::RestClient *m_client = nullptr;
    QObject *m_callbackContext = nullptr;
    QUrl m_baseUrl;
    QVariantMap m_defaultHeaders;
    QString m_networkLogSource = QStringLiteral("http");
    int m_timeoutMs = 15000;
    int m_nextRequestId = 1;
    int m_nextWaitId = 1;
    QSet<int> m_pendingRequestIds;
    QHash<int, QSharedPointer<WaitState>> m_waits;
};
