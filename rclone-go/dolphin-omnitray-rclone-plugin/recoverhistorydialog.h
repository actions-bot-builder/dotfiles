// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RECOVERHISTORYDIALOG_H
#define RECOVERHISTORYDIALOG_H

#include <QDialog>
#include <QProcess>
#include <QString>
#include <QVector>

#include "rclonehistory.h"

// Dialog for recovering a tracked file from rclone history.

class QLabel;
class QListWidget;
class QPushButton;
class QCloseEvent;

class RecoverHistoryDialog : public QDialog {
  Q_OBJECT

public:
  RecoverHistoryDialog(const QString &root, const QString &relativePath,
                       const QVector<RcloneHistoryVersion> &versions,
                       const QString &historyDirectory = QString(),
                       QWidget *parent = nullptr);

protected:
  void closeEvent(QCloseEvent *event) override;

private Q_SLOTS:
  void recover();
  void processFinished(int exitCode, QProcess::ExitStatus exitStatus);
  void processError(QProcess::ProcessError error);

private:
  void populateVersions(const QVector<RcloneHistoryVersion> &versions);

  const QString m_root;
  const QString m_relativePath;
  const QString m_historyDirectory;
  QListWidget *m_versions = nullptr;
  QLabel *m_status = nullptr;
  QPushButton *m_recover = nullptr;
  QProcess *m_process = nullptr;
};

#endif // RECOVERHISTORYDIALOG_H
