#include "timerdialog.h"

#include <common-qt/theme.h>

#include <common-qt/widgets.h>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QStandardPaths>
#include <QVariantMap>

static QString timerStatePath() {
    return qEnvironmentVariable("PIE_MENU_TIMER_STATE_PATH",
                                QStringLiteral("/dev/shm/pie_menu_timer_state"));
}

class TimerSpinBox : public QSpinBox {
public:
    explicit TimerSpinBox(QWidget *parent = nullptr) : QSpinBox(parent) {
        setFocusPolicy(Qt::WheelFocus);
        setProperty(CommonUi::StyleProperties::AllowWheel, true);
    }
protected:
    void wheelEvent(QWheelEvent *event) override {
        const int delta = event->angleDelta().y() != 0 ? event->angleDelta().y()
                                                       : event->pixelDelta().y();
        if (delta != 0) {
            stepBy(delta > 0 ? 1 : -1);
            event->accept();
            return;
        }
        QSpinBox::wheelEvent(event);
    }
};

class SpinWheelFilter : public QObject {
public:
    explicit SpinWheelFilter(QSpinBox *spin, QObject *parent = nullptr)
        : QObject(parent), m_spin(spin) {}

protected:
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Wheel) {
            auto *wheel = static_cast<QWheelEvent *>(event);
            const int delta = wheel->angleDelta().y() != 0 ? wheel->angleDelta().y()
                                                           : wheel->pixelDelta().y();
            if (delta != 0 && m_spin && m_spin->isEnabled()) {
                m_spin->stepBy(delta > 0 ? 1 : -1);
                wheel->accept();
                return true;
            }
        }
        return false;
    }

private:
    QSpinBox *m_spin = nullptr;
};

TimerDialog::TimerDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("Timer"));
    setFixedSize(300, 120);

    setupUi();

    connect(&m_tickTimer, &QTimer::timeout, this, &TimerDialog::onTick);
    connect(&m_ringTimer, &QTimer::timeout, this, &TimerDialog::onRingTimeout);
    m_ringTimer.setSingleShot(true);

    loadRunningState();
}

TimerDialog::~TimerDialog() {
    stopRinging();
}

void TimerDialog::setupUi() {
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);

    m_inputWidget = new QWidget(this);
    auto *inputLayout = new QHBoxLayout(m_inputWidget);
    inputLayout->setContentsMargins(0, 0, 0, 0);
    inputLayout->setSpacing(6);

    auto makeSpin = [this](int maxVal, const QString &suffix) {
        auto *s = new TimerSpinBox(m_inputWidget);
        s->setRange(0, maxVal);
        s->setSingleStep(1);
        s->setWrapping(true);
        s->setAlignment(Qt::AlignCenter);
        s->setSuffix(suffix);
        s->setFocusPolicy(Qt::WheelFocus);
        CommonUi::setTextStyle(s, {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Base, true});

        auto *filter = new SpinWheelFilter(s, s);
        s->installEventFilter(filter);
        if (auto *edit = s->findChild<QLineEdit *>()) {
            edit->installEventFilter(filter);
        }

        connect(s, &QSpinBox::valueChanged, this, &TimerDialog::onSpinValueChanged);

        return s;
    };

    m_hoursSpin = makeSpin(99, QStringLiteral("h"));
    m_minutesSpin = makeSpin(59, QStringLiteral("m"));
    m_secondsSpin = makeSpin(59, QStringLiteral("s"));

    inputLayout->addWidget(m_hoursSpin);
    inputLayout->addWidget(m_minutesSpin);
    inputLayout->addWidget(m_secondsSpin);
    root->addWidget(m_inputWidget);

    root->addStretch(1);

    auto *btnLayout = new QHBoxLayout();
    btnLayout->setSpacing(10);

    m_startStopButton = new QPushButton(tr("Start"), this);
    CommonUi::setStyleVariant(m_startStopButton, CommonUi::StyleVariant::Success);
    connect(m_startStopButton, &QPushButton::clicked, this, &TimerDialog::onStartClicked);

    m_resetButton = new QPushButton(tr("Reset"), this);
    connect(m_resetButton, &QPushButton::clicked, this, &TimerDialog::onResetClicked);

    m_cancelButton = new QPushButton(tr("Cancel"), this);
    connect(m_cancelButton, &QPushButton::clicked, this, &TimerDialog::onCancelClicked);

    btnLayout->addWidget(m_startStopButton);
    btnLayout->addWidget(m_resetButton);
    btnLayout->addWidget(m_cancelButton);
    root->addLayout(btnLayout);
}

void TimerDialog::setRunningUi(bool running) {
    if (running) {
        m_startStopButton->setText(tr("Stop"));
        CommonUi::setStyleVariant(m_startStopButton, CommonUi::StyleVariant::Danger);
    } else {
        m_startStopButton->setText(tr("Start"));
        CommonUi::setStyleVariant(m_startStopButton, CommonUi::StyleVariant::Success);
    }
    m_startStopButton->update();
}

void TimerDialog::loadRunningState() {
    QFile file(timerStatePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QString line = QString::fromUtf8(file.readAll()).trimmed();
    const QStringList parts = line.split(QLatin1Char('\t'));
    if (parts.size() >= 2) {
        bool ok1 = false, ok2 = false;
        const qint64 target = parts[0].toLongLong(&ok1);
        const qint64 total = parts[1].toLongLong(&ok2);
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        if (ok1 && ok2 && target > now) {
            m_targetEpoch = target;
            m_totalSeconds = total;
            m_isRunning = true;
            setRunningUi(true);
            updateRunningDisplay();
            m_tickTimer.start(1000);
        } else {
            clearState();
        }
    }
}

void TimerDialog::saveState(qint64 targetEpoch, qint64 totalSeconds) {
    QFile file(timerStatePath());
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(QStringLiteral("%1\t%2\n").arg(targetEpoch).arg(totalSeconds).toUtf8());
    }
}

void TimerDialog::clearState() {
    QFile::remove(timerStatePath());
}

void TimerDialog::onStartClicked() {
    if (m_isRinging || m_isRunning) {
        stopTimer();
        return;
    }

    const qint64 totalSecs = m_hoursSpin->value() * 3600 +
                             m_minutesSpin->value() * 60 +
                             m_secondsSpin->value();
    if (totalSecs <= 0) {
        return;
    }

    m_totalSeconds = totalSecs;
    m_targetEpoch = QDateTime::currentSecsSinceEpoch() + totalSecs;
    m_isRunning = true;
    m_isRinging = false;

    saveState(m_targetEpoch, m_totalSeconds);
    setRunningUi(true);

    updateTaskbarProgress(0.0);
    m_tickTimer.start(1000);

    showMinimized();
}

void TimerDialog::onStopClicked() {
    m_isRunning = false;
    m_tickTimer.stop();
    stopRinging();
    clearTaskbarProgress();
    clearState();
    m_targetEpoch = 0;
    m_totalSeconds = 0;
    setRunningUi(false);
}

void TimerDialog::onResetClicked() {
    m_isRunning = false;
    m_tickTimer.stop();
    stopRinging();
    clearTaskbarProgress();
    clearState();
    m_targetEpoch = 0;
    m_totalSeconds = 0;

    m_updatingSpins = true;
    m_hoursSpin->setValue(0);
    m_minutesSpin->setValue(0);
    m_secondsSpin->setValue(0);
    m_updatingSpins = false;

    setRunningUi(false);
}

void TimerDialog::onSpinValueChanged() {
    if (m_updatingSpins) {
        return;
    }
    if (m_isRunning) {
        const qint64 newRemaining = m_hoursSpin->value() * 3600 +
                                     m_minutesSpin->value() * 60 +
                                     m_secondsSpin->value();
        if (newRemaining <= 0) {
            onStopClicked();
            return;
        }
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        m_targetEpoch = now + newRemaining;
        m_totalSeconds = std::max(m_totalSeconds, newRemaining);
        saveState(m_targetEpoch, m_totalSeconds);
        updateTaskbarProgress(1.0 - static_cast<double>(newRemaining) / static_cast<double>(m_totalSeconds));
    }
}

void TimerDialog::onCancelClicked() {
    stopTimer();
}

void TimerDialog::stopTimer() {
    m_isRunning = false;
    m_tickTimer.stop();
    stopRinging();
    clearTaskbarProgress();
    clearState();
    close();
    QCoreApplication::quit();
}

void TimerDialog::onTick() {
    if (!m_isRunning) {
        return;
    }
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 remaining = m_targetEpoch - now;

    if (remaining <= 0) {
        m_isRunning = false;
        m_tickTimer.stop();
        clearTaskbarProgress();
        clearState();
        m_targetEpoch = 0;
        m_totalSeconds = 0;
        setRunningUi(false);
        m_updatingSpins = true;
        m_hoursSpin->setValue(0);
        m_minutesSpin->setValue(0);
        m_secondsSpin->setValue(0);
        m_updatingSpins = false;
        startRinging();
        return;
    }

    updateRunningDisplay();
}

void TimerDialog::updateRunningDisplay() {
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const qint64 remaining = std::max<qint64>(0, m_targetEpoch - now);
    const int h = remaining / 3600;
    const int m = (remaining % 3600) / 60;
    const int s = remaining % 60;

    m_updatingSpins = true;
    m_hoursSpin->setValue(h);
    m_minutesSpin->setValue(m);
    m_secondsSpin->setValue(s);
    m_updatingSpins = false;

    if (m_totalSeconds > 0) {
        updateTaskbarProgress(1.0 - static_cast<double>(remaining) / static_cast<double>(m_totalSeconds));
    }
}

void TimerDialog::updateTaskbarProgress(double progress) {
    QDBusMessage message = QDBusMessage::createSignal(
        QStringLiteral("/com/canonical/unity/launcherentry/1"),
        QStringLiteral("com.canonical.Unity.LauncherEntry"),
        QStringLiteral("Update"));
    QVariantMap properties;
    properties.insert(QStringLiteral("progress-visible"), true);
    properties.insert(QStringLiteral("progress"), std::clamp(progress, 0.0, 1.0));
    message << QStringLiteral("application://pie-menu.desktop") << properties;
    QDBusConnection::sessionBus().send(message);
}

void TimerDialog::clearTaskbarProgress() {
    QDBusMessage message = QDBusMessage::createSignal(
        QStringLiteral("/com/canonical/unity/launcherentry/1"),
        QStringLiteral("com.canonical.Unity.LauncherEntry"),
        QStringLiteral("Update"));
    QVariantMap properties;
    properties.insert(QStringLiteral("progress-visible"), false);
    properties.insert(QStringLiteral("progress"), 0.0);
    message << QStringLiteral("application://pie-menu.desktop") << properties;
    QDBusConnection::sessionBus().send(message);
}

void TimerDialog::startRinging() {
    m_isRinging = true;
    setRunningUi(true);

    setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    show();
    raise();
    activateWindow();
    setFocus();
    m_startStopButton->setFocus();

    QString iconName = QStringLiteral("pie-menu");
    const QString iconFile = QStandardPaths::locate(
        QStandardPaths::GenericDataLocation, QStringLiteral("icons/hicolor/scalable/apps/pie-menu.png"));
    if (!iconFile.isEmpty()) {
        iconName = iconFile;
    }

    const QString notifyCmd = QStringLiteral(
        "ACTION=$(notify-send -a \"Pie Menu\" -i \"%1\" -u low --action=\"default=Dismiss\" \"Timer Finished\" \"Timer has elapsed.\") && [ -n \"$ACTION\" ] && { playerctl play; pkill -f pie_menu; }"
    ).arg(iconName);

    QProcess::startDetached(QStringLiteral("bash"), {QStringLiteral("-c"), notifyCmd});

    pauseAudio();

    // Installed under share/pie_menu, or overridden for a checkout run: never
    // an absolute path into one user's home directory.
    QString ringtonePath = qEnvironmentVariable("PIE_MENU_RINGTONE");
    if (ringtonePath.isEmpty()) {
        ringtonePath = QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                              QStringLiteral("pie_menu/ringtone.wav"));
    }
    if (ringtonePath.isEmpty()) {
        qWarning() << "pie_menu: no ringtone found (install share/pie_menu/ringtone.wav or "
                      "set PIE_MENU_RINGTONE)";
        QApplication::beep();
        return;
    }

    m_soundProcess = new QProcess(this);
    connect(m_soundProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this](int, QProcess::ExitStatus) {
        if (m_isRinging) {
            stopRinging();
            setRunningUi(false);
        }
    });
    m_soundProcess->start(QStringLiteral("mpv"),
                          {QStringLiteral("--no-video"), QStringLiteral("--really-quiet"),
                           ringtonePath});

    connect(m_soundProcess, &QProcess::errorOccurred, this, [this, ringtonePath](QProcess::ProcessError err) {
        if (err == QProcess::FailedToStart && m_soundProcess) {
            m_soundProcess->deleteLater();
            m_soundProcess = new QProcess(this);
            connect(m_soundProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                    this, [this](int, QProcess::ExitStatus) {
                if (m_isRinging) {
                    stopRinging();
                    setRunningUi(false);
                }
            });
            m_soundProcess->start(QStringLiteral("pw-play"), {ringtonePath});
        }
    });

    m_ringTimer.start(60000);
}

void TimerDialog::onRingTimeout() {
    if (m_isRinging) {
        stopRinging();
        setRunningUi(false);
    }
}

void TimerDialog::stopRinging() {
    m_ringTimer.stop();
    m_isRinging = false;
    if (m_soundProcess) {
        m_soundProcess->disconnect(this);
        m_soundProcess->terminate();
        m_soundProcess->kill();
        m_soundProcess->deleteLater();
        m_soundProcess = nullptr;
    }
    resumeAudio();
}

void TimerDialog::pauseAudio() {
    m_pausedPlayers.clear();
    m_genericPaused = false;

    QProcess proc;
    proc.start(QStringLiteral("playerctl"), {QStringLiteral("-l")});
    if (proc.waitForFinished(1000) && proc.exitStatus() == QProcess::NormalExit) {
        const QStringList players = QString::fromUtf8(proc.readAllStandardOutput())
                                        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (const QString &p : players) {
            const QString name = p.trimmed();
            if (name.isEmpty()) {
                continue;
            }
            QProcess statusProc;
            statusProc.start(QStringLiteral("playerctl"), {QStringLiteral("-p"), name, QStringLiteral("status")});
            if (statusProc.waitForFinished(500) && statusProc.exitStatus() == QProcess::NormalExit) {
                const QString st = QString::fromUtf8(statusProc.readAllStandardOutput()).trimmed();
                if (st.compare(QStringLiteral("Playing"), Qt::CaseInsensitive) == 0) {
                    m_pausedPlayers.append(name);
                    QProcess::execute(QStringLiteral("playerctl"), {QStringLiteral("-p"), name, QStringLiteral("pause")});
                }
            }
        }
    } else {
        QProcess fallback;
        fallback.start(QStringLiteral("playerctl"), {QStringLiteral("status")});
        if (fallback.waitForFinished(500) && fallback.exitStatus() == QProcess::NormalExit) {
            if (QString::fromUtf8(fallback.readAllStandardOutput()).contains(QStringLiteral("Playing"), Qt::CaseInsensitive)) {
                m_genericPaused = true;
                QProcess::execute(QStringLiteral("playerctl"), {QStringLiteral("pause")});
            }
        }
    }
}

void TimerDialog::resumeAudio() {
    for (const QString &name : m_pausedPlayers) {
        QProcess::startDetached(QStringLiteral("playerctl"), {QStringLiteral("-p"), name, QStringLiteral("play")});
    }
    m_pausedPlayers.clear();

    if (m_genericPaused) {
        QProcess::startDetached(QStringLiteral("playerctl"), {QStringLiteral("play")});
        m_genericPaused = false;
    }
}

void TimerDialog::handleIpc(const QString &payload) {
    if (payload == QStringLiteral("stop")) {
        stopTimer();
    } else {
        showNormal();
        raise();
        activateWindow();
    }
}

void TimerDialog::closeEvent(QCloseEvent *event) {
    if (m_isRinging) {
        stopRinging();
    }
    clearState();
    QDialog::closeEvent(event);
}

