#pragma once

#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <chrono>
#include <cstdint>
#include <optional>

// Monitor discovery and geometry manager.

enum class MonitorType {
    InternalBacklight,
    Ddc
};

struct MonitorInfo {
    QString id;
    QString name;
    const char *icon = "󰍹";
    uint32_t brightness = 50;
    MonitorType monitorType = MonitorType::Ddc;
    QString backlightDevice;
    uint32_t maxBrightness = 100;
    uint32_t ddcBus = 0;
    std::chrono::steady_clock::time_point lastCommandSent =
        std::chrono::steady_clock::now() - std::chrono::seconds(10);
    std::optional<uint32_t> pendingBrightness;
};

class MonitorManager : public QObject {
    Q_OBJECT
public:
    explicit MonitorManager(QObject *parent = nullptr);
    /// Drains the background commands: no qprocess/ddcutil call may still be
    /// running when the process tears down and the singleton is destroyed.
    ~MonitorManager() override;

    QList<MonitorInfo> detectMonitors();
    QList<MonitorInfo> detectMonitorsSync();
    /// detectMonitors() off the GUI thread; emits monitorsDetected() on the
    /// owning thread instead of letting callers iterate widget statics.
    void detectMonitorsInBackground();

    bool reconcileDdcMonitors(QList<MonitorInfo> &monitors, const QList<QPair<uint32_t, QString>> &desired);
    void applyBrightness(MonitorInfo &mon, uint32_t percent);
    void flushPending(QList<MonitorInfo> &monitors);

    static void setInternalBrightness(const QString &device, uint32_t maxBrightness, uint32_t pct);
    static void setDdcBrightness(uint32_t bus, uint32_t percent);
    static std::optional<uint32_t> readCachedDdcBrightness(uint32_t bus);
    static std::optional<uint32_t> queryDdcBrightnessSync(uint32_t bus);
    static std::optional<QList<QPair<uint32_t, QString>>> loadDdcCacheOpt();
    static void saveDdcCache(const QList<QPair<uint32_t, QString>> &list);
    static std::optional<QList<QPair<uint32_t, QString>>> tryDetectDdcList();

    static uint32_t readWlDimBrightness();
    static uint32_t parseWlDimAlphaFromState(const QString &stateContent, bool dimmerRunning);
    static QString wlDimAlphaArg(uint32_t brightnessPercent);
    void applyWlDim(uint32_t brightnessPercent);
    void flushWlDim();

signals:
    void brightnessQueried(uint32_t bus, uint32_t value);
    void monitorsDetected(const QList<MonitorInfo> &monitors);

private:
    /// Owned pool: every brightness/query command runs here and the destructor
    /// waits for it, unlike the detached threads this replaced.
    QThreadPool m_pool;
    std::optional<uint32_t> m_pendingWlDim;
    bool m_wlDimInFlight = false;
    QTimer m_wlDimTimer;
};
