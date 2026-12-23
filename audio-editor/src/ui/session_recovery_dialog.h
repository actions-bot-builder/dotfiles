#pragma once

#include "../project/session_store.h"

#include <QDialog>

class QListWidget;

/// Startup picker for sessions a crash left in `/tmp`: each row shows the time
/// the window started (HH:mm:ss) and how much it held.
class SessionRecoveryDialog : public QDialog {
  Q_OBJECT

public:
  explicit SessionRecoveryDialog(const QList<SessionStore::RecoverableSession> &sessions,
                                 QWidget *parent = nullptr);

  /// Directory of the selected session, empty when nothing is selected.
  QString selectedDirectory() const;

private:
  QList<SessionStore::RecoverableSession> m_sessions;
  QListWidget *m_list = nullptr;
};
