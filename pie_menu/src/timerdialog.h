#pragma once

#include <QDialog>
#include <QProcess>
#include <QStringList>
#include <QTimer>

// Dialog for setting pie menu timers.

class QLabel;
class QSpinBox;
class QPushButton;

class TimerDialog : public QDialog {
    Q_OBJECT
public:
    explicit TimerDialog(QWidget *parent = nullptr);
    ~TimerDialog() override;

    void handleIpc(const QString &payload);
    void stopTimer();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onStartClicked();
    void onStopClicked();
    void onResetClicked();
    void onCancelClicked();
    void onSpinValueChanged();
    void onTick();
    void onRingTimeout();

private:
    void setupUi();
    void setRunningUi(bool running);
    void loadRunningState();
    void saveState(qint64 targetEpoch, qint64 totalSeconds);
    void clearState();
    void updateRunningDisplay();
    void startRinging();
    void updateTaskbarProgress(double progress);
    void clearTaskbarProgress();
    void stopRinging();

    void pauseAudio();
    void resumeAudio();

    QWidget *m_inputWidget = nullptr;
    QSpinBox *m_hoursSpin = nullptr;
    QSpinBox *m_minutesSpin = nullptr;
    QSpinBox *m_secondsSpin = nullptr;

    QPushButton *m_startStopButton = nullptr;
    QPushButton *m_resetButton = nullptr;
    QPushButton *m_cancelButton = nullptr;

    QTimer m_tickTimer;
    QTimer m_ringTimer;

    qint64 m_targetEpoch = 0;
    qint64 m_totalSeconds = 0;
    bool m_isRunning = false;
    bool m_isRinging = false;
    bool m_updatingSpins = false;

    QProcess *m_soundProcess = nullptr;

    QStringList m_pausedPlayers;
    bool m_genericPaused = false;
};
