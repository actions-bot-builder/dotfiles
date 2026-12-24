#pragma once

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

class QTimer;
class WatchlistClient;

namespace CommonUi {
class MeterBar;
}

/// TVmaze batch scan options. The daemon owns the skip heuristics, so the
/// dialog asks it for the scan plan instead of filtering the show list here.
class TvmazeSyncDialog : public QDialog {
  Q_OBJECT
public:
  explicit TvmazeSyncDialog(WatchlistClient *workspace, QWidget *parent = nullptr);

  QCheckBox *forceAllOption() const { return m_forceAllCheck; }

protected:
  void closeEvent(QCloseEvent *event) override;

private slots:
  void onStartClicked();
  void onOptionToggled();

private:
  void setupUi();
  void requestPreview();
  void applyPreview(bool success, int trackedCount, int selectedCount);

  WatchlistClient *m_client = nullptr;
  QTimer *m_previewTimer = nullptr;
  /// Bumped per request so a superseded answer cannot repaint the labels.
  int m_previewSerial = 0;
  bool m_isRunning = false;
  bool m_cancelled = false;

  QLabel *m_infoLabel = nullptr;
  QCheckBox *m_includeEndedCheck = nullptr;
  QCheckBox *m_includeFutureCheck = nullptr;
  QCheckBox *m_forceAllCheck = nullptr;

  CommonUi::MeterBar *m_progressBar = nullptr;
  QLabel *m_statusLabel = nullptr;
  QPushButton *m_startBtn = nullptr;
  QPushButton *m_closeBtn = nullptr;
};
