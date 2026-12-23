// SPDX-License-Identifier: GPL-3.0-or-later
#include "recoverhistorydialog.h"

#include <QCloseEvent>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileInfo>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QStandardPaths>
#include <QVBoxLayout>

RecoverHistoryDialog::RecoverHistoryDialog(
    const QString &root, const QString &relativePath,
    const QVector<RcloneHistoryVersion> &versions,
    const QString &historyDirectory,
    QWidget *parent)
    : QDialog(parent),
      m_root(root),
      m_relativePath(relativePath),
      m_historyDirectory(historyDirectory) {
  setWindowTitle(tr("Recover from history"));
  auto *layout = new QVBoxLayout(this);
  layout->addWidget(new QLabel(QFileInfo(relativePath).fileName(), this));
  layout->addWidget(new QLabel(relativePath, this));
  layout->addWidget(new QLabel(tr("Select a version to recover."), this));

  m_versions = new QListWidget(this);
  populateVersions(versions);
  layout->addWidget(m_versions);
  layout->addWidget(new QLabel(
      tr("The current file will be saved to history before it is replaced."), this));
  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  m_recover = buttons->addButton(tr("Recover"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);
  connect(m_recover, &QPushButton::clicked, this, &RecoverHistoryDialog::recover);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  m_process = new QProcess(this);
  connect(m_process, &QProcess::finished, this,
          &RecoverHistoryDialog::processFinished);
  connect(m_process, &QProcess::errorOccurred, this,
          &RecoverHistoryDialog::processError);
}

void RecoverHistoryDialog::populateVersions(
    const QVector<RcloneHistoryVersion> &versions) {
  m_versions->clear();
  for (const auto &version : versions) {
    auto *item = new QListWidgetItem(
        tr("%1    %2 bytes")
            .arg(version.archivedAt().toLocalTime().toString(
                QLocale().dateTimeFormat(QLocale::ShortFormat)))
            .arg(version.size),
        m_versions);
    item->setData(Qt::UserRole, version.epochNs);
  }
  if (!versions.isEmpty()) {
    m_versions->setCurrentRow(0);
  }
}

void RecoverHistoryDialog::recover() {
  if (m_process->state() != QProcess::NotRunning || !m_versions->currentItem()) {
    return;
  }
  const QString executable = QStandardPaths::findExecutable(QStringLiteral("mytoolbox"));
  if (executable.isEmpty()) {
    m_status->setText(tr("Could not find mytoolbox."));
    return;
  }
  m_recover->setEnabled(false);
  m_status->setText(tr("Waiting for synchronization to finish…"));
  m_process->start(executable, {
      QStringLiteral("history"), QStringLiteral("restore"),
      QStringLiteral("--root"), m_root,
      QStringLiteral("--file"), m_relativePath,
      QStringLiteral("--epoch"),
      QString::number(m_versions->currentItem()->data(Qt::UserRole).toLongLong())});
}

void RecoverHistoryDialog::processFinished(int exitCode,
                                           QProcess::ExitStatus exitStatus) {
  const QString error = QString::fromLocal8Bit(m_process->readAllStandardError()).trimmed();
  if (exitStatus != QProcess::NormalExit || exitCode != 0) {
    populateVersions(
        RcloneHistory::versions(m_root, m_relativePath, m_historyDirectory));
    m_recover->setEnabled(true);
    m_status->setText(error.isEmpty() ? tr("Recovery failed.") : error);
    return;
  }
  populateVersions(
      RcloneHistory::versions(m_root, m_relativePath, m_historyDirectory));
  m_recover->setEnabled(false);
  m_status->setText(QString::fromLocal8Bit(m_process->readAllStandardOutput()).trimmed());
  m_recover->setText(tr("Recovered"));
}

void RecoverHistoryDialog::processError(QProcess::ProcessError error) {
  if (error == QProcess::FailedToStart) {
    m_recover->setEnabled(true);
    m_status->setText(tr("Could not start mytoolbox: %1").arg(m_process->errorString()));
  }
}

void RecoverHistoryDialog::closeEvent(QCloseEvent *event) {
  if (m_process->state() != QProcess::NotRunning) {
    event->ignore();
    m_status->setText(tr("Recovery is still running."));
    return;
  }
  QDialog::closeEvent(event);
}
