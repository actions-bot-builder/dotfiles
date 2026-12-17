// SPDX-License-Identifier: GPL-3.0-or-later
#include "sharelinkdialog.h"

#include "rclonelinks.h"

#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSysInfo>
#include <QVBoxLayout>

ShareLinkDialog::ShareLinkDialog(const QString &localPath, const QString &remote,
                                 const QString &remoteRoot,
                                 const QString &relativePath,
                                 const QString &rcloneConfig,
                                 const QString &backend,
                                 const QString &linksDir, bool expireSupported,
                                 QWidget *parent)
    : QDialog(parent),
      m_localPath(localPath),
      m_remote(remote),
      m_remoteRoot(remoteRoot),
      m_relativePath(relativePath),
      m_rcloneConfig(rcloneConfig),
      m_backend(backend),
      m_linksDir(linksDir) {
  setWindowTitle(tr("Share %1 link").arg(m_remote));

  auto *layout = new QVBoxLayout(this);

  auto *fileLabel = new QLabel(m_localPath, this);
  fileLabel->setWordWrap(true);
  fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(fileLabel);

  m_expiry = new QComboBox(this);
  m_expiry->addItem(tr("Never"), QString());
  m_expiry->addItem(tr("1 hour"), QStringLiteral("1h"));
  m_expiry->addItem(tr("1 day"), QStringLiteral("1d"));
  m_expiry->addItem(tr("7 days"), QStringLiteral("7d"));
  m_expiry->addItem(tr("30 days"), QStringLiteral("30d"));
  m_expiry->addItem(tr("1 year"), QStringLiteral("1y"));
  if (expireSupported) {
    m_expiry->setEditable(true);
    m_expiry->setToolTip(
        tr("An rclone duration such as 1h, 7d, or 30d. Leave it as Never for "
           "the backend default."));
  } else {
    m_expiry->setEnabled(false);
    m_expiry->setToolTip(
        tr("This remote's rclone backend does not support link expiry."));
  }

  auto *form = new QFormLayout;
  form->addRow(tr("Expires:"), m_expiry);
  layout->addLayout(form);

  auto *linkRow = new QHBoxLayout;
  m_linkEdit = new QLineEdit(this);
  m_linkEdit->setReadOnly(true);
  m_linkEdit->setPlaceholderText(
      tr("The link appears here once it is created."));
  m_copyButton = new QPushButton(tr("Copy"), this);
  m_copyButton->setEnabled(false);
  linkRow->addWidget(m_linkEdit);
  linkRow->addWidget(m_copyButton);
  layout->addLayout(linkRow);

  m_status = new QLabel(this);
  m_status->setWordWrap(true);
  layout->addWidget(m_status);

  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  m_createButton =
      buttons->addButton(tr("Create link"), QDialogButtonBox::ActionRole);
  layout->addWidget(buttons);

  connect(m_createButton, &QPushButton::clicked, this,
          &ShareLinkDialog::createLink);
  connect(m_copyButton, &QPushButton::clicked, this,
          &ShareLinkDialog::copyLink);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

  m_process = new QProcess(this);
  connect(m_process, &QProcess::finished, this,
          &ShareLinkDialog::onProcessFinished);
  connect(m_process, &QProcess::errorOccurred, this,
          &ShareLinkDialog::onProcessError);

  resize(560, sizeHint().height());
}

QString ShareLinkDialog::selectedExpire() const {
  if (m_expiry == nullptr || !m_expiry->isEnabled()) {
    return {};
  }
  const int index = m_expiry->currentIndex();
  if (index >= 0 && m_expiry->itemText(index) == m_expiry->currentText()) {
    return m_expiry->itemData(index).toString();
  }
  const QString typed = m_expiry->currentText().trimmed();
  return typed == tr("Never") ? QString() : typed;
}

void ShareLinkDialog::setStatus(const QString &text) {
  m_status->setText(text);
}

void ShareLinkDialog::createLink() {
  if (m_process->state() != QProcess::NotRunning) {
    return;
  }

  const QString target = RcloneLinks::remoteTarget(m_remoteRoot, m_relativePath);
  if (target.isEmpty()) {
    setStatus(tr("The remote path for this file is empty."));
    return;
  }

  m_link.clear();
  m_linkEdit->clear();
  m_copyButton->setEnabled(false);
  m_createButton->setEnabled(false);
  m_createButton->setText(tr("Creating link\u2026"));
  setStatus(tr("Creating link\u2026"));

  m_process->start(RcloneLinks::rcloneBinaryPath(),
                   RcloneLinks::linkArguments(m_rcloneConfig, target,
                                              selectedExpire(), false));
}

void ShareLinkDialog::copyLink() {
  if (m_link.isEmpty()) {
    return;
  }
  QGuiApplication::clipboard()->setText(m_link);
  setStatus(tr("Link copied to the clipboard."));
}

void ShareLinkDialog::onProcessFinished(int exitCode,
                                        QProcess::ExitStatus exitStatus) {
  const QString standardError =
      QString::fromLocal8Bit(m_process->readAllStandardError()).trimmed();
  const QString standardOutput =
      QString::fromLocal8Bit(m_process->readAllStandardOutput());

  QString link;
  if (exitStatus != QProcess::NormalExit || exitCode != 0 ||
      !RcloneLinks::parseLinkOutput(standardOutput, &link)) {
    m_createButton->setText(tr("Create link"));
    m_createButton->setEnabled(true);
    setStatus(standardError.isEmpty()
                  ? tr("rclone could not create the link.")
                  : standardError);
    return;
  }

  linkCreated(link);
}

void ShareLinkDialog::onProcessError(QProcess::ProcessError error) {
  if (error != QProcess::FailedToStart) {
    return;
  }
  m_createButton->setText(tr("Create link"));
  m_createButton->setEnabled(true);
  setStatus(tr("Could not run rclone: %1").arg(m_process->errorString()));
}

void ShareLinkDialog::linkCreated(const QString &link) {
  m_link = link;
  m_linkEdit->setText(link);
  m_linkEdit->selectAll();
  m_copyButton->setEnabled(true);
  QGuiApplication::clipboard()->setText(link);

  m_createButton->setText(tr("Link created"));
  m_createButton->setEnabled(false);

  RcloneLinkEntry entry;
  entry.remote = m_remote;
  entry.remoteRoot = m_remoteRoot;
  entry.remotePath = m_relativePath;
  entry.target = RcloneLinks::remoteTarget(m_remoteRoot, m_relativePath);
  entry.backend = m_backend;
  entry.hostname = QSysInfo::machineHostName();
  entry.localPath = m_localPath;
  entry.url = link;
  entry.createdAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
  entry.expire = selectedExpire();

  if (RcloneLinks::writeEntry(m_linksDir, entry)) {
    setStatus(tr("Link created and copied to the clipboard."));
  } else {
    setStatus(tr("Link created and copied, but it could not be recorded in %1.")
                  .arg(m_linksDir));
  }
}
