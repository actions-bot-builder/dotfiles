#include "dotfiles-qt/contract_revision.h"

#include <common-qt/rest_client.h>

#include <QEventLoop>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUrlQuery>

namespace DotfilesQt {

namespace {

/// A slow `gh auth token` is waiting on the network; continue without a token.
constexpr int kTokenLookupTimeoutMs = 3000;

QString tokenFromEnvironment() {
  for (const char *name : {"GH_TOKEN", "GITHUB_TOKEN"}) {
    const QString value = qEnvironmentVariable(name).trimmed();
    if (!value.isEmpty()) {
      return value;
    }
  }
  return {};
}

QString tokenFromGhCli() {
  QProcess process;
  process.setProgram(QStringLiteral("gh"));
  process.setArguments({QStringLiteral("auth"), QStringLiteral("token")});
  process.start();
  if (!process.waitForStarted(kTokenLookupTimeoutMs)) {
    return {};
  }
  if (!process.waitForFinished(kTokenLookupTimeoutMs)) {
    process.kill();
    process.waitForFinished(200);
    return {};
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return {};
  }
  return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

struct GitHubResponse {
  int status = 0;
  QByteArray body;
  QNetworkReply::NetworkError error = QNetworkReply::NoError;
  QString errorString;
  bool timedOut = false;
};

/// Callers run before the first window exists, so the request is synchronous
/// with its own event loop and a hard time budget.
GitHubResponse getBlocking(CommonUi::RestClient &client, const QNetworkRequest &request,
                           int timeoutMs) {
  GitHubResponse response;
  QNetworkReply *reply = client.sendRawRequest(request, "GET", {}, timeoutMs);

  QEventLoop loop;
  QTimer guard;
  guard.setSingleShot(true);
  QObject::connect(&guard, &QTimer::timeout, &loop, [&]() {
    response.timedOut = true;
    loop.quit();
  });
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  guard.start(timeoutMs);
  if (!reply->isFinished()) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
  guard.stop();

  if (response.timedOut || !reply->isFinished()) {
    reply->abort();
    reply->deleteLater();
    response.timedOut = true;
    return response;
  }

  response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  response.body = reply->readAll();
  response.error = reply->error();
  response.errorString = reply->errorString();
  reply->deleteLater();
  return response;
}

} // namespace

QString gitHubToken() {
  QString environmentToken = tokenFromEnvironment();
  if (!environmentToken.isEmpty()) {
    return environmentToken;
  }
  return tokenFromGhCli();
}

PublishedContractRevision
fetchPublishedContractRevision(const QUrl &apiRoot, const QString &repo,
                               const QString &filePath, const QString &ref,
                               int timeoutMs, const QString &token) {
  PublishedContractRevision result;
  if (!apiRoot.isValid() || apiRoot.isEmpty() || repo.isEmpty() || filePath.isEmpty()) {
    result.notice = QStringLiteral("no GitHub location configured");
    return result;
  }

  const QString resolvedToken = token.isEmpty() ? gitHubToken() : token;
  if (resolvedToken.isEmpty()) {
    result.notice = QStringLiteral("no GitHub token (set GH_TOKEN or run `gh auth login`)");
    return result;
  }

  CommonUi::RestClient client(apiRoot);
  const int budget = qMax(1, timeoutMs);
  client.setTimeout(budget);
  client.setNetworkLogSource(QStringLiteral("ContractRevision"));

  QUrlQuery query;
  query.addQueryItem(QStringLiteral("ref"), ref);
  const QString path =
      QStringLiteral("repos/%1/contents/%2").arg(repo, filePath);

  QNetworkRequest request(client.urlForPath(path, query));
  request.setRawHeader("Accept", "application/vnd.github.raw");
  request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
  request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + resolvedToken.toUtf8());

  const GitHubResponse response = getBlocking(client, request, budget);
  if (response.timedOut) {
    result.notice = QStringLiteral("GitHub request timed out");
    return result;
  }
  if (response.error != QNetworkReply::NoError || response.status < 200 ||
      response.status >= 300) {
    result.notice = response.status > 0
                        ? QStringLiteral("GitHub returned %1").arg(response.status)
                        : response.errorString;
    return result;
  }

  const QString revision = QString::fromUtf8(response.body).trimmed();
  // A JSON envelope means the media type was ignored; comparing it would block
  // every client over a transport detail.
  if (revision.isEmpty() || revision.contains(QLatin1Char('{')) ||
      revision.contains(QLatin1Char('\n'))) {
    result.notice = QStringLiteral("GitHub returned an unexpected response shape");
    return result;
  }

  result.available = true;
  result.revision = revision;
  return result;
}

CommitOrder compareBuildWithOrigin(const QUrl &apiRoot, const QString &repo,
                                   const QString &buildCommit, const QString &ref,
                                   int timeoutMs, const QString &token) {
  if (!apiRoot.isValid() || apiRoot.isEmpty() || repo.isEmpty() ||
      buildCommit.isEmpty() || ref.isEmpty()) {
    return CommitOrder::Unknown;
  }

  const QString resolvedToken = token.isEmpty() ? gitHubToken() : token;
  if (resolvedToken.isEmpty()) {
    return CommitOrder::Unknown;
  }

  CommonUi::RestClient client(apiRoot);
  const int budget = qMax(1, timeoutMs);
  client.setTimeout(budget);
  client.setNetworkLogSource(QStringLiteral("ContractRevision"));

  const QString path =
      QStringLiteral("repos/%1/compare/%2...%3").arg(repo, buildCommit, ref);
  QNetworkRequest request(client.urlForPath(path));
  request.setRawHeader("Accept", "application/vnd.github+json");
  request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
  request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + resolvedToken.toUtf8());

  const GitHubResponse response = getBlocking(client, request, budget);
  if (response.timedOut || response.error != QNetworkReply::NoError ||
      response.status < 200 || response.status >= 300) {
    // 404 is what GitHub answers for a commit it has never seen; either way it
    // is not an answer that origin holds newer work.
    return CommitOrder::Unknown;
  }

  const QJsonDocument document = QJsonDocument::fromJson(response.body);
  if (!document.isObject()) {
    return CommitOrder::Unknown;
  }
  const QString order = document.object().value(QStringLiteral("status")).toString();
  if (order == QLatin1String("ahead")) {
    return CommitOrder::OriginAhead;
  }
  if (order == QLatin1String("behind")) {
    return CommitOrder::BuildAhead;
  }
  if (order == QLatin1String("diverged")) {
    return CommitOrder::Diverged;
  }
  if (order == QLatin1String("identical")) {
    return CommitOrder::Identical;
  }
  return CommitOrder::Unknown;
}

} // namespace DotfilesQt
