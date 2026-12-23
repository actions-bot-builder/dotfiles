#include <dotfiles-qt/update_log_dialog.h>

#include <dotfiles-qt/app_updater.h>

#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QFile>
#include <QFontDatabase>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextCursor>
#include <QTimer>
#include <QVBoxLayout>

namespace DotfilesQt {
namespace {

constexpr int kPollMs = 250;
constexpr int kDialogWidth = 720;
constexpr int kDialogHeight = 420;

/// The status file holds the exit code and nothing else; empty means the run
/// has not finished.
QString readExitStatus(const QString &statusPath) {
  QFile file(statusPath);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return QString::fromUtf8(file.readAll()).trimmed();
}

} // namespace

UpdateLogDialog::UpdateLogDialog(const QString &appName, QWidget *parent)
    : QDialog(parent), m_appName(appName) {
  setWindowTitle(tr("Updating %1").arg(appName));
  setAttribute(Qt::WA_DeleteOnClose);
  resize(kDialogWidth, kDialogHeight);

  auto *layout = new QVBoxLayout(this);
  layout->setSpacing(8);

  m_summary = new QLabel(tr("Starting the update..."), this);
  m_summary->setObjectName(QStringLiteral("updateSummary"));
  m_summary->setWordWrap(true);
  layout->addWidget(m_summary);

  m_output = new QPlainTextEdit(this);
  m_output->setReadOnly(true);
  m_output->setLineWrapMode(QPlainTextEdit::NoWrap);
  m_output->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
  layout->addWidget(m_output, 1);

  auto *buttons = new QDialogButtonBox(this);
  m_close = buttons->addButton(tr("Close"), QDialogButtonBox::RejectRole);
  connect(m_close, &QPushButton::clicked, this, &QDialog::close);
  layout->addWidget(buttons);

  m_timer = new QTimer(this);
  m_timer->setInterval(kPollMs);
  connect(m_timer, &QTimer::timeout, this, &UpdateLogDialog::poll);
}

void UpdateLogDialog::watch(const QString &logPath) {
  m_logPath = logPath;
  m_statusPath = appUpdateStatusPath(m_appName);
  m_summary->setText(tr("Updating %1. The app restarts with the new build when the "
                        "install finishes.")
                         .arg(m_appName));
  m_offset = 0;
  m_timer->start();
  QTimer::singleShot(0, this, &UpdateLogDialog::poll);
}

void UpdateLogDialog::showFinished(const QString &logPath) {
  m_logPath = logPath;
  m_statusPath = appUpdateStatusPath(m_appName);
  m_timer->stop();
  appendNewOutput();
  const QString status = readExitStatus(m_statusPath);
  if (status.isEmpty()) {
    m_summary->setText(tr("The update did not finish. The output above is all it printed."));
    return;
  }
  finishWith(status.toInt());
}

void UpdateLogDialog::poll() {
  appendNewOutput();
  const QString status = readExitStatus(m_statusPath);
  if (!status.isEmpty()) {
    finishWith(status.toInt());
  }
}

void UpdateLogDialog::appendNewOutput() {
  if (m_logPath.isEmpty()) {
    return;
  }
  QFile file(m_logPath);
  if (!file.open(QIODevice::ReadOnly)) {
    return;
  }
  // A new run truncates the log; start over instead of seeking past the end.
  if (file.size() < m_offset) {
    m_offset = 0;
  }
  if (!file.seek(m_offset)) {
    return;
  }
  const QByteArray chunk = file.readAll();
  m_offset += chunk.size();
  if (chunk.isEmpty()) {
    return;
  }
  QTextCursor cursor = m_output->textCursor();
  cursor.movePosition(QTextCursor::End);
  cursor.insertText(QString::fromUtf8(chunk));
  m_output->moveCursor(QTextCursor::End);
}

void UpdateLogDialog::finishWith(int exitCode) {
  if (m_done) {
    return;
  }
  m_done = true;
  m_timer->stop();
  m_summary->setText(exitCode == 0
                         ? tr("Update finished. %1 now runs the new build.").arg(m_appName)
                         : tr("Update failed (exit %1). The output above says why.")
                               .arg(exitCode));
  m_close->setFocus();
}

void UpdateLogDialog::closeEvent(QCloseEvent *event) {
  // Shown once: the relaunched app must not ask again about this run.
  clearAppUpdatePending(m_appName);
  QDialog::closeEvent(event);
}

}
