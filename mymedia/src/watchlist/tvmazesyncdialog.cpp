#include "watchlist/tvmazesyncdialog.h"
#include <common-qt/prelude.h>
#include "core/styles.h"
#include "watchlist/watchlistclient.h"

#include <common-qt/icons.h>
#include <common-qt/meter_bar.h>
#include <common-qt/widgets.h>


TvmazeSyncDialog::TvmazeSyncDialog(WatchlistClient *workspace, QWidget *parent)
    : QDialog(parent), m_client(workspace) {
  setupUi();
  m_previewTimer = new QTimer(this);
  m_previewTimer->setSingleShot(true);
  m_previewTimer->setInterval(150);
  connect(m_previewTimer, &QTimer::timeout, this, &TvmazeSyncDialog::requestPreview);
  onOptionToggled();
}

void TvmazeSyncDialog::setupUi() {
  setWindowTitle("TVmaze Batch Update");
  resize(520, 370);

  auto *rootLayout = new QVBoxLayout(this);
  rootLayout->setContentsMargins(14, 14, 14, 14);
  rootLayout->setSpacing(10);

  auto *titleLabel = new QLabel("TVmaze Season Scanner", this);
  CommonUi::setStyleVariant(titleLabel, CommonUi::StyleVariant::Title);
  rootLayout->addWidget(titleLabel);

  m_infoLabel = new QLabel(this);
  m_infoLabel->setObjectName(QStringLiteral("tvmazeScanInfo"));
  CommonUi::setStyleVariant(m_infoLabel, CommonUi::StyleVariant::Muted);
  m_infoLabel->setWordWrap(true);
  rootLayout->addWidget(m_infoLabel);

  auto *optionsGroup = new QWidget(this);
  CommonUi::setStyleVariant(optionsGroup, CommonUi::StyleVariant::Panel);
  auto *optionsLayout = new QVBoxLayout(optionsGroup);
  optionsLayout->setContentsMargins(8, 8, 8, 8);
  optionsLayout->setSpacing(8);

  auto *optionsHeader = new QLabel("Override Skip Heuristics:", optionsGroup);
  CommonUi::setStyleVariant(optionsHeader, CommonUi::StyleVariant::Section);
  optionsLayout->addWidget(optionsHeader);

  m_includeEndedCheck = new QCheckBox("Update ended shows (Status: Ended)", optionsGroup);
  m_includeEndedCheck->setChecked(true);
  connect(m_includeEndedCheck, &QCheckBox::toggled, this, &TvmazeSyncDialog::onOptionToggled);
  optionsLayout->addWidget(m_includeEndedCheck);

  m_includeFutureCheck = new QCheckBox("Update shows with future premiere dates", optionsGroup);
  m_includeFutureCheck->setChecked(true);
  connect(m_includeFutureCheck, &QCheckBox::toggled, this, &TvmazeSyncDialog::onOptionToggled);
  optionsLayout->addWidget(m_includeFutureCheck);

  m_forceAllCheck = new QCheckBox("Force refresh all series (bypass all heuristics)", optionsGroup);
  m_forceAllCheck->setChecked(true);
  connect(m_forceAllCheck, &QCheckBox::toggled, this, [this](bool checked) {
    if (checked) {
      m_includeEndedCheck->setChecked(true);
      m_includeFutureCheck->setChecked(true);
    }
    onOptionToggled();
  });
  optionsLayout->addWidget(m_forceAllCheck);

  rootLayout->addWidget(optionsGroup);

  m_progressBar = new CommonUi::MeterBar(this);
  m_progressBar->setRange(0, 100);
  m_progressBar->setValue(0);
  m_progressBar->setFillRole(CommonUi::ColorRole::Success);
  rootLayout->addWidget(m_progressBar);

  m_statusLabel = new QLabel("Ready to scan.", this);
  m_statusLabel->setObjectName(QStringLiteral("tvmazeScanStatus"));
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Status);
  rootLayout->addWidget(m_statusLabel);

  rootLayout->addStretch(1);

  auto *btnRow = new QHBoxLayout();
  btnRow->addStretch(1);

  m_closeBtn = new QPushButton("Close", this);
  connect(m_closeBtn, &QPushButton::clicked, this, &QDialog::accept);
  btnRow->addWidget(m_closeBtn);

  m_startBtn = new QPushButton("Start Scan", this);
  m_startBtn->setObjectName(QStringLiteral("tvmazeScanStart"));
  m_startBtn->setIcon(CommonUi::Icons::refresh());
  CommonUi::setStyleVariant(m_startBtn, CommonUi::StyleVariant::Success);
  connect(m_startBtn, &QPushButton::clicked, this, &TvmazeSyncDialog::onStartClicked);
  btnRow->addWidget(m_startBtn);

  rootLayout->addLayout(btnRow);
}

void TvmazeSyncDialog::onOptionToggled() {
  if (m_isRunning) {
    return;
  }
  // The daemon decides which series a scan with these options touches; the
  // dialog only renders the answer.
  m_previewSerial++;
  m_startBtn->setEnabled(false);
  m_statusLabel->setText(QStringLiteral("Checking the scan plan…"));
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Status);
  if (m_previewTimer) {
    m_previewTimer->start();
  } else {
    requestPreview();
  }
}

void TvmazeSyncDialog::requestPreview() {
  if (m_isRunning) {
    return;
  }
  const bool forceAll = m_forceAllCheck->isChecked();
  const bool includeEnded = m_includeEndedCheck->isChecked() || forceAll;
  const bool includeFuture = m_includeFutureCheck->isChecked() || forceAll;
  const int serial = m_previewSerial;
  QPointer<TvmazeSyncDialog> guard(this);
  if (!m_client) {
    applyPreview(false, 0, 0);
    return;
  }
  m_client->batchUpdatePreview(
      forceAll, includeEnded, includeFuture,
      [guard, serial](bool success, int trackedCount, int selectedCount) {
        if (!guard || guard->m_previewSerial != serial) {
          return;
        }
        guard->applyPreview(success, trackedCount, selectedCount);
      });
}

void TvmazeSyncDialog::applyPreview(bool success, int trackedCount, int selectedCount) {
  if (m_isRunning) {
    return;
  }
  if (!success) {
    m_infoLabel->setText(QStringLiteral("Tracked series: —  •  Scan plan unavailable"));
    m_statusLabel->setText(QStringLiteral("Could not reach the watchlist daemon. "
                                          "Start it, then reopen this dialog."));
    CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Error);
    m_startBtn->setEnabled(false);
    return;
  }

  m_infoLabel->setText(QStringLiteral("Tracked series: %1  •  Selected to update: %2")
                           .arg(trackedCount)
                           .arg(selectedCount));
  if (selectedCount == 0) {
    m_statusLabel->setText(QStringLiteral("Nothing to update with these options."));
  } else {
    m_statusLabel->setText(QStringLiteral("Ready to update %1 series.").arg(selectedCount));
  }
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Status);
  m_startBtn->setEnabled(selectedCount > 0);
}

void TvmazeSyncDialog::onStartClicked() {
  const bool forceAll = m_forceAllCheck->isChecked();
  const bool includeEnded = m_includeEndedCheck->isChecked() || forceAll;
  const bool includeFuture = m_includeFutureCheck->isChecked() || forceAll;

  m_isRunning = true;
  m_cancelled = false;

  m_startBtn->setEnabled(false);
  m_includeEndedCheck->setEnabled(false);
  m_includeFutureCheck->setEnabled(false);
  m_forceAllCheck->setEnabled(false);

  m_progressBar->setIndeterminate(true);
  m_progressBar->setCaption(QStringLiteral("Updating…"));
  m_statusLabel->setText(QStringLiteral("Updating series…"));
  CommonUi::setStyleVariant(m_statusLabel, CommonUi::StyleVariant::Status);

  // The scan outlives the dialog when the user closes it mid-update.
  QPointer<TvmazeSyncDialog> guard(this);
  if (!m_client) {
    return;
  }
  m_client->batchUpdateShows(
      forceAll, includeEnded, includeFuture, [guard](bool success, int updatedCount) {
        if (!guard) {
          return;
        }
        guard->m_isRunning = false;
        guard->m_progressBar->setIndeterminate(false);
        if (guard->m_cancelled) {
          return;
        }
        if (success) {
          guard->m_progressBar->setValue(100);
          guard->m_progressBar->setCaption(QStringLiteral("100%"));
          guard->m_statusLabel->setText(
              QStringLiteral("✓ Finished! Updated %1 series.").arg(updatedCount));
          CommonUi::setStyleVariant(guard->m_statusLabel, CommonUi::StyleVariant::StatusSuccess);
        } else {
          guard->m_progressBar->setValue(0);
          guard->m_progressBar->setCaption(QString());
          guard->m_statusLabel->setText(
              QStringLiteral("Update failed. Check that the watchlist daemon "
                             "is running."));
          CommonUi::setStyleVariant(guard->m_statusLabel, CommonUi::StyleVariant::Error);
        }
        guard->m_closeBtn->setText(QStringLiteral("Done"));
        guard->m_closeBtn->setDefault(true);
      });
}

void TvmazeSyncDialog::closeEvent(QCloseEvent *event) {
  m_cancelled = true;
  m_isRunning = false;
  QDialog::closeEvent(event);
}
