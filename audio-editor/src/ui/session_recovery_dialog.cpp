#include "session_recovery_dialog.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

SessionRecoveryDialog::SessionRecoveryDialog(
    const QList<SessionStore::RecoverableSession> &sessions, QWidget *parent)
    : QDialog(parent), m_sessions(sessions) {
  setWindowTitle(QStringLiteral("Restore Session"));
  resize(440, 260);

  auto *layout = new QVBoxLayout(this);
  layout->addWidget(new QLabel(
      QStringLiteral("Audio Editor did not shut down cleanly. Pick a session to restore:"),
      this));

  m_list = new QListWidget(this);
  m_list->setObjectName(QStringLiteral("sessionRecoveryList"));
  for (const SessionStore::RecoverableSession &session : m_sessions) {
    m_list->addItem(QStringLiteral("%1  —  %2 track(s), %3 clip(s)")
                        .arg(session.startedAtLabel)
                        .arg(session.trackCount)
                        .arg(session.clipCount));
  }
  if (m_list->count() > 0) {
    m_list->setCurrentRow(0);
  }
  layout->addWidget(m_list, 1);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  buttons->button(QDialogButtonBox::Ok)->setText(QStringLiteral("Restore"));
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
}

QString SessionRecoveryDialog::selectedDirectory() const {
  const int row = m_list ? m_list->currentRow() : -1;
  if (row < 0 || row >= m_sessions.size()) {
    return QString();
  }
  return m_sessions.at(row).directoryPath;
}
