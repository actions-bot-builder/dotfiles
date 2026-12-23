#pragma once

#include <common-qt/small_button.h>
#include <dotfiles-qt/update_checker.h>

#include <functional>

class QEvent;
class QWidget;

namespace DotfilesQt {

/// Bottom-right "update available" chip. It runs the background check itself
/// and stays hidden unless the checkout or published app release is newer.
///
/// A source build updates through its checkout script. An installed release
/// opens the Python release manager, which owns CPU selection and installation.
class UpdateNotice : public CommonUi::SmallButton {
  Q_OBJECT
public:
  explicit UpdateNotice(QString appName, QWidget *parent = nullptr);

  /// Creates the notice on `host`, anchors it there across resizes, and checks
  /// for an available update once the event loop starts. Every app launch calls
  /// this so the latest published manifest or source revision is consulted.
  static UpdateNotice *attachTo(QWidget *host, const QString &appName,
                                const QString &updateTarget = {});

  /// The app directory whose `install` target updates this app; defaults to the
  /// app name, which differs only where the directory is named differently.
  void setUpdateTarget(const QString &appDir);

  /// Starts the check once; later calls are ignored.
  void checkForUpdates(const QList<VersionScope> &scopes = buildScopes(),
                       const QString &branch = buildBranch(),
                       int timeoutMs = 5000);

  /// Fills the tooltip with the source revisions or release versions.
  void setUpdateDetail(const QString &localRevision,
                       const QString &remoteRevision,
                       bool releaseVersionCheck = false);

  /// Pins the chip to the host's bottom-right corner; call again on resize.
  void anchorToHost();

  QString dismissedRevision() const;
  static QString dismissedRevisionFor(const QString &appName);

  /// Replaces the click action, for tests. The notice is then dismissed instead
  /// of updating.
  void setActivateHandler(std::function<void()> handler);

signals:
  void activated();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  void activate();
  void persistDismissal();
  void openReleaseManager();
  void beginUpdate();
  void replayPendingUpdate();

  QString m_appName;
  QString m_updateTarget;
  QString m_remoteRevision;
  bool m_releaseVersionCheck = false;
  VersionChecker *m_checker = nullptr;
  std::function<void()> m_activateHandler;
};

} // namespace DotfilesQt
