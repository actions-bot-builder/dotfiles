#include "dotfiles-qt/update_notice.h"

#include <common-qt/design_tokens.h>
#include <common-qt/icons.h>
#include <common-qt/json_store.h>
#include <common-qt/theme.h>
#include <dotfiles-qt/app_updater.h>
#include <dotfiles-qt/update_log_dialog.h>

#include <common-qt/widgets.h>

#include <QCoreApplication>
#include <QEvent>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

namespace DotfilesQt {

Q_LOGGING_CATEGORY(lcUpdate, "dotfiles.update")

namespace {

constexpr int kNoticeMargin = CommonUi::DesignTokens::Spacing::Space12;

QString statePath(const QString &appName) {
  return CommonUi::JsonStore::hostConfigPath(appName,
                                             QStringLiteral("update.json"));
}

} // namespace
UpdateNotice::UpdateNotice(QString appName, QWidget *parent)
    : CommonUi::SmallButton(parent), m_appName(std::move(appName)) {
  setText(tr("Update available"));
  const QIcon icon = QIcon::fromTheme(
      QStringLiteral("software-update-available"),
      style()->standardIcon(QStyle::SP_BrowserReload));
  // The gold chip is a light surface: flatten multi-colour theme artwork to
  // the same WCAG contrast ink the label uses instead of leaving a white glyph.
  setIcon(CommonUi::Icons::recolored(
      icon, CommonUi::contrastTextColor(
                CommonUi::themeColor(CommonUi::ColorRole::Warning))));
  setIconSize(QSize(12, 12));
  CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Gold);
  hide();
  connect(this, &QPushButton::clicked, this, &UpdateNotice::activate);
  if (QWidget *host = parentWidget()) {
    host->installEventFilter(this);
  }
  // A run that replaced the binary while this app was stopped left its output
  // behind for the instance it relaunched.
  QTimer::singleShot(0, this, [this]() { replayPendingUpdate(); });
}

UpdateNotice *UpdateNotice::attachTo(QWidget *host, const QString &appName,
                                     const QString &updateTarget) {
  if (!host) {
    return nullptr;
  }
  auto *notice = new UpdateNotice(appName, host);
  if (!updateTarget.isEmpty()) {
    notice->setUpdateTarget(updateTarget);
  }
  QTimer::singleShot(0, notice, [notice]() { notice->checkForUpdates(); });
  return notice;
}

void UpdateNotice::setUpdateTarget(const QString &appDir) {
  m_updateTarget = appDir;
}

bool UpdateNotice::eventFilter(QObject *watched, QEvent *event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize &&
      isVisible()) {
    anchorToHost();
  }
  return CommonUi::SmallButton::eventFilter(watched, event);
}

void UpdateNotice::checkForUpdates(const QList<VersionScope> &scopes,
                                   const QString &branch, int timeoutMs) {
  if (m_checker) {
    return;
  }
  m_releaseVersionCheck = !appUpdateCheckoutAvailable(buildRepoRoot());
  m_checker =
      new VersionChecker(QUrl(QStringLiteral("https://api.github.com")), this);
  m_checker->setCompletionHandler([this](const VersionCheckResult &result) {
    if (!result.outdated) {
      qCDebug(lcUpdate) << "No update:" << result.notice;
      return;
    }
    if (!result.remoteRevision.isEmpty() &&
        result.remoteRevision == dismissedRevision()) {
      qCDebug(lcUpdate) << "Update dismissed:" << result.notice;
      return;
    }
    qCDebug(lcUpdate) << "Update available:" << result.notice;
    setUpdateDetail(result.localRevision, result.remoteRevision,
                    result.releaseVersionCheck);
    show();
    anchorToHost();
  });
  if (m_releaseVersionCheck) {
    m_checker->startReleaseCheck(buildReleaseComponent(), buildReleaseVersion(),
                                 timeoutMs);
  } else {
    m_checker->start(scopes, branch, timeoutMs);
  }
}

void UpdateNotice::setUpdateDetail(const QString &localRevision,
                                   const QString &remoteRevision,
                                   bool releaseVersionCheck) {
  m_remoteRevision = remoteRevision;
  m_releaseVersionCheck = releaseVersionCheck;
  if (releaseVersionCheck) {
    setToolTip(tr("A published update is available for this app.\n\n"
                  "  installed: %1\n  latest:    %2\n\n"
                  "Click to update this app with the CommonUI Apps Installer.")
                   .arg(localRevision, remoteRevision));
    return;
  }
  setToolTip(tr("Origin has content this app or its dependencies do not.\n\n"
                "  local:    %1\n  origin:   %2\n\n"
                "Click to pull, rebuild and reinstall this app.")
                 .arg(localRevision.left(12), remoteRevision.left(12)));
}

void UpdateNotice::anchorToHost() {
  QWidget *host = parentWidget();
  if (!host) {
    return;
  }
  const int margin = CommonUi::scalePx(kNoticeMargin);
  adjustSize();
  // REGRESSION GUARD: Reserve host-declared bottom chrome (e.g. a footer bar)
  // so the update badge does not overlap bottom-right panel actions.
  const int bottomInset = host->property("commonUiBottomOverlayInset").toInt();
  move(qMax(0, host->width() - width() - margin),
       qMax(0, host->height() - height() - margin - bottomInset));
  raise();
}

QString UpdateNotice::dismissedRevision() const {
  return dismissedRevisionFor(m_appName);
}

QString UpdateNotice::dismissedRevisionFor(const QString &appName) {
  const QJsonObject state = CommonUi::JsonStore::read(statePath(appName));
  const QString dismissedUpdate =
      state.value(QStringLiteral("dismissed_update")).toString();
  return dismissedUpdate.isEmpty()
             ? state.value(QStringLiteral("dismissed_commit")).toString()
             : dismissedUpdate;
}

void UpdateNotice::setActivateHandler(std::function<void()> handler) {
  m_activateHandler = std::move(handler);
}

void UpdateNotice::persistDismissal() {
  if (m_remoteRevision.isEmpty()) {
    return;
  }
  CommonUi::JsonStore::update(statePath(m_appName), [this](QJsonObject &state) {
    state.insert(QStringLiteral("dismissed_update"), m_remoteRevision);
  });
}

void UpdateNotice::activate() {
  emit activated();
  hide();
  if (m_activateHandler) {
    persistDismissal();
    m_activateHandler();
    return;
  }
  beginUpdate();
}

void UpdateNotice::beginUpdate() {
  if (m_releaseVersionCheck) {
    installReleaseUpdate();
    return;
  }
  AppUpdateRequest request;
  request.appName = m_appName;
  request.appDir = m_updateTarget.isEmpty() ? m_appName : m_updateTarget;
  request.repoRoot = buildRepoRoot();
  request.relaunchBinary = QCoreApplication::applicationFilePath();

  markAppUpdatePending(m_appName);
  const AppUpdateStart start = startAppUpdate(request);
  if (!start.started) {
    clearAppUpdatePending(m_appName);
    QMessageBox::warning(this, tr("Update %1").arg(m_appName), start.error);
    return;
  }
  auto *dialog = new UpdateLogDialog(m_appName, parentWidget());
  dialog->watch(start.logPath);
  dialog->show();
}

void UpdateNotice::installReleaseUpdate() {
  const QString installer =
      QStandardPaths::findExecutable(QStringLiteral("commonui-installer"));
  if (installer.isEmpty()) {
    QMessageBox::information(this, tr("Update %1").arg(m_appName),
                             tr("Install the CommonUI Apps Installer package "
                                "to manage this app's release versions."));
    return;
  }
  const QString component = buildReleaseComponent();
  if (component.isEmpty()) {
    QMessageBox::warning(parentWidget(), tr("Update %1").arg(m_appName),
                         tr("This app has no release component configured."));
    return;
  }

  auto *process = new QProcess(this);
  connect(process, &QProcess::errorOccurred, this,
          [this, process](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart) {
              return;
            }
            QMessageBox::warning(parentWidget(), tr("Update %1").arg(m_appName),
                                 tr("Could not start the CommonUI Apps Installer."));
            process->deleteLater();
          });
  connect(process,
          qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this, process](int exitCode, QProcess::ExitStatus exitStatus) {
            const QString output =
                QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
              QMessageBox::warning(
                  parentWidget(), tr("Update %1").arg(m_appName),
                  output.isEmpty()
                      ? tr("The CommonUI Apps Installer could not start this update.")
                      : output);
            }
            process->deleteLater();
          });
  process->start(installer, {QStringLiteral("sync"), component});
}

void UpdateNotice::replayPendingUpdate() {
  if (!appUpdatePending(m_appName)) {
    return;
  }
  auto *dialog = new UpdateLogDialog(m_appName, parentWidget());
  dialog->showFinished(appUpdateLogPath(m_appName));
  dialog->show();
}

} // namespace DotfilesQt
