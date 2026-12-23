// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef SHARELINKDIALOG_H
#define SHARELINKDIALOG_H

#include <QDialog>
#include <QProcess>
#include <QString>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

/**
 * @brief Creates an rclone public link for one tracked file or folder.
 *
 * The dialog mirrors "rclone link": optional expiry, the resulting URL in a
 * read-only field, and automatic clipboard copy once the link exists.
 */
class ShareLinkDialog : public QDialog {
  Q_OBJECT

public:
  ShareLinkDialog(const QString &localPath, const QString &remote,
                  const QString &remoteRoot, const QString &relativePath,
                  const QString &rcloneConfig, const QString &backend,
                  const QString &linksDir, bool expireSupported,
                  QWidget *parent = nullptr);

private Q_SLOTS:
  void createLink();
  void copyLink();
  void onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus);
  void onProcessError(QProcess::ProcessError error);

private:
  QString selectedExpire() const;
  void setStatus(const QString &text);
  void linkCreated(const QString &link);

  const QString m_localPath;
  const QString m_remote;
  const QString m_remoteRoot;
  const QString m_relativePath;
  const QString m_rcloneConfig;
  const QString m_backend;
  const QString m_linksDir;

  QString m_link;
  QComboBox *m_expiry = nullptr;
  QPushButton *m_createButton = nullptr;
  QLineEdit *m_linkEdit = nullptr;
  QPushButton *m_copyButton = nullptr;
  QLabel *m_status = nullptr;
  QProcess *m_process = nullptr;
};

#endif // SHARELINKDIALOG_H
