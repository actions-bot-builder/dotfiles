#pragma once

#include <QDialog>
#include <QString>

class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTimer;

namespace DotfilesQt {

/// Shows what an app update printed: followed live while the updater runs, and
/// replayed from the log when the app is the relaunched instance.
///
/// The install step stops the running app, so a run that succeeds takes this
/// dialog with it; the relaunched app shows the finished log instead.
class UpdateLogDialog : public QDialog {
  Q_OBJECT

public:
  explicit UpdateLogDialog(const QString &appName, QWidget *parent = nullptr);

  /// Follows the log as the run writes it, until it reports an exit status.
  void watch(const QString &logPath);

  /// Shows a log whose run is already over.
  void showFinished(const QString &logPath);

protected:
  void closeEvent(QCloseEvent *event) override;

private:
  void poll();
  void appendNewOutput();
  void finishWith(int exitCode);

  QString m_appName;
  QString m_logPath;
  QString m_statusPath;
  QLabel *m_summary = nullptr;
  QPlainTextEdit *m_output = nullptr;
  QPushButton *m_close = nullptr;
  QTimer *m_timer = nullptr;
  qint64 m_offset = 0;
  bool m_done = false;
};

}
