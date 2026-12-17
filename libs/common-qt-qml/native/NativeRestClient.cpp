#include "NativeRestClient.h"

#include <common-qt/pending_network_tracker.h>
#include <common-qt/rest_client.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QUrlQuery>

#include <limits>
#include <utility>

namespace {

QVariantMap errorInfoMap(const CommonUi::ApiErrorInfo &error) {
    return {
        {QStringLiteral("httpStatus"), error.httpStatus},
        {QStringLiteral("statusText"), CommonUi::apiErrorStatusText(error.httpStatus)},
        {QStringLiteral("endpoint"), error.endpoint},
        {QStringLiteral("method"), error.method},
        {QStringLiteral("errorCode"), error.errorCode},
        {QStringLiteral("message"), error.message},
        {QStringLiteral("rawResponse"), QString::fromUtf8(error.rawResponse)},
    };
}

QVariant jsonValue(const QJsonDocument &document) {
    if (document.isObject()) {
        return document.object().toVariantMap();
    }
    if (document.isArray()) {
        return document.array().toVariantList();
    }
    return {};
}

QHash<QByteArray, QByteArray> rawHeaders(const QVariantMap &headers) {
    QHash<QByteArray, QByteArray> result;
    for (auto it = headers.cbegin(); it != headers.cend(); ++it) {
        result.insert(it.key().toUtf8(), it.value().toString().toUtf8());
    }
    return result;
}

void addQueryItem(QUrlQuery &query, const QString &name, const QVariant &value) {
    if (value.metaType().id() == QMetaType::QVariantList) {
        for (const QVariant &entry : value.toList()) {
            query.addQueryItem(name, entry.toString());
        }
        return;
    }
    if (value.metaType().id() == QMetaType::QStringList) {
        for (const QString &entry : value.toStringList()) {
            query.addQueryItem(name, entry);
        }
        return;
    }
    query.addQueryItem(name, value.toString());
}

}

NativeRestClient::NativeRestClient(QObject *parent)
    : QObject(parent),
      m_client(new CommonUi::RestClient({}, this)),
      m_callbackContext(new QObject(this)) {
    CommonUi::PendingNetworkTracker::instance().registerManager(
        &m_client->networkAccessManager());
}

NativeRestClient::~NativeRestClient() {
    // Invalidate RestClient's callback context before aborting its replies.
    delete m_callbackContext;
    m_callbackContext = nullptr;
    delete m_client;
    m_client = nullptr;

    for (const QSharedPointer<WaitState> &wait : std::as_const(m_waits)) {
        if (wait && wait->timer) {
            wait->timer->stop();
            delete wait->timer;
        }
    }
    m_waits.clear();
}

QUrl NativeRestClient::baseUrl() const {
    return m_baseUrl;
}

void NativeRestClient::setBaseUrl(const QUrl &baseUrl) {
    if (m_baseUrl == baseUrl) {
        return;
    }
    m_baseUrl = baseUrl;
    m_client->setBaseUrl(m_baseUrl);
    emit baseUrlChanged();
}

int NativeRestClient::timeoutMs() const {
    return m_timeoutMs;
}

void NativeRestClient::setTimeoutMs(int timeoutMs) {
    const int boundedTimeout = qMax(1, timeoutMs);
    if (m_timeoutMs == boundedTimeout) {
        return;
    }
    m_timeoutMs = boundedTimeout;
    m_client->setTimeout(m_timeoutMs);
    emit timeoutMsChanged();
}

QVariantMap NativeRestClient::defaultHeaders() const {
    return m_defaultHeaders;
}

void NativeRestClient::setDefaultHeaders(const QVariantMap &headers) {
    if (m_defaultHeaders == headers) {
        return;
    }
    m_defaultHeaders = headers;
    m_client->setDefaultHeaders(rawHeaders(m_defaultHeaders));
    emit defaultHeadersChanged();
}

QString NativeRestClient::networkLogSource() const {
    return m_networkLogSource;
}

void NativeRestClient::setNetworkLogSource(const QString &source) {
    const QString normalizedSource = source.trimmed();
    if (normalizedSource.isEmpty() || m_networkLogSource == normalizedSource) {
        return;
    }
    m_networkLogSource = normalizedSource;
    m_client->setNetworkLogSource(m_networkLogSource);
    emit networkLogSourceChanged();
}

int NativeRestClient::pendingRequestCount() const {
    return m_pendingRequestIds.size();
}

bool NativeRestClient::hasPendingRequests() const {
    return !m_pendingRequestIds.isEmpty();
}

int NativeRestClient::getJson(const QString &path, const QVariantMap &queryValues) {
    QUrlQuery query;
    for (auto it = queryValues.cbegin(); it != queryValues.cend(); ++it) {
        addQueryItem(query, it.key(), it.value());
    }
    return startRequest([this, path, query](JsonCallback callback) {
        m_client->getJson(m_callbackContext, path, query, std::move(callback));
    });
}

int NativeRestClient::postJson(const QString &path, const QVariantMap &body) {
    const QJsonObject jsonBody = QJsonObject::fromVariantMap(body);
    return startRequest([this, path, jsonBody](JsonCallback callback) {
        m_client->postJson(m_callbackContext, path, jsonBody, std::move(callback));
    });
}

int NativeRestClient::postGraphql(const QString &path, const QString &query,
                                  const QVariantMap &variables) {
    const QJsonObject jsonVariables = QJsonObject::fromVariantMap(variables);
    return startRequest([this, path, query, jsonVariables](JsonCallback callback) {
        m_client->postGraphql(m_callbackContext, path, query, jsonVariables,
                              std::move(callback));
    });
}

bool NativeRestClient::hasTrackedPendingRequests() const {
    return CommonUi::PendingNetworkTracker::instance().hasPendingRequests();
}

int NativeRestClient::waitForTrackedRequests(int timeoutMs) {
    const int waitId = nextWaitId();
    auto wait = QSharedPointer<WaitState>::create();
    wait->timer = new QTimer(this);
    wait->timer->setInterval(10);
    wait->elapsed.start();
    wait->timeoutMs = qMax(0, timeoutMs);
    m_waits.insert(waitId, wait);

    connect(wait->timer, &QTimer::timeout, this,
            [this, waitId]() { pollTrackedWait(waitId); });
    wait->timer->start();
    QTimer::singleShot(0, this, [this, waitId]() { pollTrackedWait(waitId); });
    return waitId;
}

int NativeRestClient::startRequest(RequestStarter starter) {
    const int requestId = nextRequestId();
    m_pendingRequestIds.insert(requestId);

    const QPointer<NativeRestClient> guard(this);
    starter([guard, requestId](bool success, const QJsonDocument &document,
                               const CommonUi::ApiErrorInfo &error) {
        if (guard) {
            guard->finishRequest(requestId, success, document, error);
        }
    });

    emit pendingRequestCountChanged();
    return requestId;
}

void NativeRestClient::finishRequest(int requestId, bool success,
                                     const QJsonDocument &document,
                                     const CommonUi::ApiErrorInfo &error) {
    if (!m_pendingRequestIds.remove(requestId)) {
        return;
    }

    const QVariant response = jsonValue(document);
    const QVariantMap errorInfo = success ? QVariantMap{} : errorInfoMap(error);
    const QPointer<NativeRestClient> guard(this);
    emit pendingRequestCountChanged();
    if (guard) {
        emit requestFinished(requestId, success, response, errorInfo);
    }
}

void NativeRestClient::pollTrackedWait(int waitId) {
    const auto it = m_waits.constFind(waitId);
    if (it == m_waits.cend()) {
        return;
    }
    const QSharedPointer<WaitState> wait = it.value();
    const bool trackedPending = hasTrackedPendingRequests();
    const bool timedOut = wait->elapsed.elapsed() >= wait->timeoutMs;
    if (trackedPending && !timedOut) {
        return;
    }

    const bool completed = !hasTrackedPendingRequests();
    QTimer *timer = wait->timer;
    m_waits.remove(waitId);
    if (timer) {
        timer->stop();
        timer->deleteLater();
    }
    emit trackedRequestsWaitFinished(waitId, completed);
}

int NativeRestClient::nextRequestId() {
    while (m_pendingRequestIds.contains(m_nextRequestId)) {
        m_nextRequestId = m_nextRequestId == std::numeric_limits<int>::max()
            ? 1
            : m_nextRequestId + 1;
    }
    const int requestId = m_nextRequestId;
    m_nextRequestId = m_nextRequestId == std::numeric_limits<int>::max()
        ? 1
        : m_nextRequestId + 1;
    return requestId;
}

int NativeRestClient::nextWaitId() {
    while (m_waits.contains(m_nextWaitId)) {
        m_nextWaitId = m_nextWaitId == std::numeric_limits<int>::max()
            ? 1
            : m_nextWaitId + 1;
    }
    const int waitId = m_nextWaitId;
    m_nextWaitId = m_nextWaitId == std::numeric_limits<int>::max()
        ? 1
        : m_nextWaitId + 1;
    return waitId;
}
