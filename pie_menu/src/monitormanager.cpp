#include "monitormanager.h"

#include <common-qt/prelude.h>
#include <QRunnable>
#include <atomic>

static const char *DDC_LIST_CACHE = "/dev/shm/pie_menu_ddc_valid";
static constexpr uint64_t DDC_MIN_INTERVAL_MS = 150;
static constexpr qint64 DDC_CACHE_TTL_SECS = 600;
static std::atomic<bool> s_ddcDetectRunning{false};

struct DrmConnectorInfo {
    QString name;
    bool isInternal = false;
    bool active = false;
    std::optional<QString> modelName;
};

static std::optional<QString> parseEdidModelName(const QByteArray &edid) {
    if (edid.size() < 128) {
        return std::nullopt;
    }

    const int offsets[] = {54, 72, 90, 108};
    for (int offset : offsets) {
        if (offset + 18 <= edid.size()) {
            const auto *block = reinterpret_cast<const unsigned char *>(edid.constData() + offset);
            if (block[0] == 0 && block[1] == 0 && block[2] == 0 && (block[3] == 0xFC || block[3] == 0xFE)) {
                QString text = QString::fromUtf8(reinterpret_cast<const char *>(block + 5), 13).trimmed();
                while (text.endsWith(QLatin1Char('\0')) || text.endsWith(QLatin1Char('\r')) ||
                       text.endsWith(QLatin1Char('\n'))) {
                    text.chop(1);
                }
                text = text.trimmed();
                if (!text.isEmpty()) {
                    return text;
                }
            }
        }
    }

    const auto *bytes = reinterpret_cast<const unsigned char *>(edid.constData());
    const uint16_t b8 = bytes[8];
    const uint16_t b9 = bytes[9];
    const uint16_t mfgRaw = (b8 << 8) | b9;
    const uint8_t c1 = ((mfgRaw >> 10) & 0x1F);
    const uint8_t c2 = ((mfgRaw >> 5) & 0x1F);
    const uint8_t c3 = (mfgRaw & 0x1F);

    if (c1 >= 1 && c1 <= 26 && c2 >= 1 && c2 <= 26 && c3 >= 1 && c3 <= 26) {
        const QString mfg = QStringLiteral("%1%2%3")
                                .arg(QChar('A' + c1 - 1))
                                .arg(QChar('A' + c2 - 1))
                                .arg(QChar('A' + c3 - 1));
        const uint16_t prodId = bytes[10] | (static_cast<uint16_t>(bytes[11]) << 8);
        return QStringLiteral("%1 %2").arg(mfg, QString::number(prodId, 16).rightJustified(4, '0').toUpper());
    }

    return std::nullopt;
}

static void pushParsedDisplay(QList<QPair<uint32_t, QString>> &out, bool valid,
                              const std::optional<uint32_t> &bus,
                              const std::optional<QString> &monitor,
                              const std::optional<QString> &drm) {
    if (!valid || !bus.has_value()) {
        return;
    }

    const uint32_t busVal = *bus;

    std::optional<QString> name;
    if (monitor.has_value() && !monitor->trimmed().isEmpty()) {
        name = monitor;
    }

    if (!name.has_value() && drm.has_value()) {
        const QString edidPath = QStringLiteral("/sys/class/drm/%1/edid").arg(*drm);
        QFile edidFile(edidPath);
        if (edidFile.open(QIODevice::ReadOnly)) {
            name = parseEdidModelName(edidFile.readAll());
        }
    }

    QString finalName;
    if (name.has_value()) {
        finalName = *name;
    } else if (drm.has_value()) {
        finalName = *drm;
    } else {
        finalName = QStringLiteral("Display %1").arg(busVal);
    }

    for (const auto &item : out) {
        if (item.first == busVal) {
            return;
        }
    }

    out.append({busVal, finalName});
}

static QList<QPair<uint32_t, QString>> parseDdcutilDetectBrief(const QString &text) {
    QList<QPair<uint32_t, QString>> out;
    bool valid = false;
    std::optional<uint32_t> bus = std::nullopt;
    std::optional<QString> monitor = std::nullopt;
    std::optional<QString> drm = std::nullopt;

    const QStringList lines = text.split(QLatin1Char('\n'));
    for (const QString &rawLine : lines) {
        const QString t = rawLine.trimmed();

        if (t.startsWith(QStringLiteral("Display ")) || t.startsWith(QStringLiteral("Invalid display"))) {
            pushParsedDisplay(out, valid, bus, monitor, drm);
            valid = t.startsWith(QStringLiteral("Display "));
            bus.reset();
            monitor.reset();
            drm.reset();
            continue;
        }

        if (!valid) {
            continue;
        }

        const QString lower = t.toLower();
        if (lower.contains(QStringLiteral("ddc communication failed")) ||
            lower.contains(QStringLiteral("laptop display"))) {
            valid = false;
            continue;
        }

        if (t.startsWith(QStringLiteral("I2C bus:"))) {
            const QString rest = t.mid(8);
            const int pos = rest.lastIndexOf(QStringLiteral("i2c-"));
            if (pos >= 0) {
                QString numStr;
                for (int i = pos + 4; i < rest.size(); ++i) {
                    if (rest[i].isDigit()) {
                        numStr.append(rest[i]);
                    } else {
                        break;
                    }
                }
                bool ok = false;
                const uint32_t b = numStr.toUInt(&ok);
                if (ok) {
                    bus = b;
                }
            }
        } else if (t.startsWith(QStringLiteral("DRM connector:")) ||
                   t.startsWith(QStringLiteral("DRM_connector:"))) {
            const int colon = t.indexOf(QLatin1Char(':'));
            drm = t.mid(colon + 1).trimmed();
        } else if (t.startsWith(QStringLiteral("Monitor:")) || t.startsWith(QStringLiteral("Model:"))) {
            const int colon = t.indexOf(QLatin1Char(':'));
            const QString s = t.mid(colon + 1).trimmed();
            QString clean = s;
            const int secondColon = s.indexOf(QLatin1Char(':'));
            if (secondColon >= 0) {
                clean = s.mid(secondColon + 1).trimmed();
                const int thirdColon = clean.indexOf(QLatin1Char(':'));
                if (thirdColon >= 0) {
                    clean = clean.left(thirdColon).trimmed();
                }
            }
            if (!clean.isEmpty()) {
                monitor = clean;
            }
        }
    }

    pushParsedDisplay(out, valid, bus, monitor, drm);
    return out;
}

static std::optional<std::tuple<QString, uint32_t, uint32_t>> findBestBacklightDevice() {
    struct Candidate {
        QString name;
        uint32_t current = 0;
        uint32_t max = 0;
    };
    std::vector<Candidate> candidates;

    const QDir backlightDir(QStringLiteral("/sys/class/backlight"));
    const QStringList entries = backlightDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &name : entries) {
        const QString dirPath = QStringLiteral("/sys/class/backlight/%1").arg(name);
        QFile maxFile(dirPath + QStringLiteral("/max_brightness"));
        QFile curFile(dirPath + QStringLiteral("/brightness"));
        QFile actualFile(dirPath + QStringLiteral("/actual_brightness"));

        QString maxStr;
        if (maxFile.open(QIODevice::ReadOnly)) {
            maxStr = QString::fromUtf8(maxFile.readAll()).trimmed();
            maxFile.close();
        }

        QString curStr;
        if (curFile.open(QIODevice::ReadOnly)) {
            curStr = QString::fromUtf8(curFile.readAll()).trimmed();
            curFile.close();
        } else if (actualFile.open(QIODevice::ReadOnly)) {
            curStr = QString::fromUtf8(actualFile.readAll()).trimmed();
            actualFile.close();
        }

        if (!maxStr.isEmpty() && !curStr.isEmpty()) {
            bool okMax = false;
            bool okCur = false;
            const uint32_t maxB = maxStr.toUInt(&okMax);
            const uint32_t curB = curStr.toUInt(&okCur);
            if (okMax && okCur && maxB > 0) {
                candidates.push_back({name, curB, maxB});
            }
        }
    }

    if (candidates.empty()) {
        return std::nullopt;
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
        auto score = [](const QString &name) {
            if (name == QStringLiteral("intel_backlight")) return 0;
            if (name.startsWith(QStringLiteral("amdgpu"))) return 1;
            if (name.contains(QStringLiteral("intel"))) return 2;
            if (name.contains(QStringLiteral("nvidia"))) return 3;
            if (!name.startsWith(QStringLiteral("acpi_video"))) return 4;
            return 10;
        };
        return score(a.name) < score(b.name);
    });

    return std::tuple<QString, uint32_t, uint32_t>{candidates[0].name, candidates[0].current, candidates[0].max};
}

MonitorManager::MonitorManager(QObject *parent)
    : QObject(parent) {
    m_pool.setMaxThreadCount(2);
    m_wlDimTimer.setSingleShot(true);
    m_wlDimTimer.setInterval(50);
    connect(&m_wlDimTimer, &QTimer::timeout, this, &MonitorManager::flushWlDim);
}

MonitorManager::~MonitorManager() {
    m_wlDimTimer.stop();
    // QProcess has no cancellation: the wait is bounded by the short-lived
    // busctl/ddcutil calls, and it is the only thing keeping a worker from
    // outliving this object.
    m_pool.waitForDone();
    if (m_pendingWlDim.has_value()) {
        const QString alphaArg = wlDimAlphaArg(*m_pendingWlDim);
        m_pendingWlDim.reset();
        if (alphaArg.isEmpty()) {
            QProcess::execute(QStringLiteral("wl-dim"), {QStringLiteral("stop")});
        } else {
            QProcess::execute(QStringLiteral("wl-dim"), {QStringLiteral("-a"), alphaArg});
        }
    }
}

void MonitorManager::detectMonitorsInBackground() {
    m_pool.start(QRunnable::create([this]() {
        const QList<MonitorInfo> monitors = detectMonitors();
        QMetaObject::invokeMethod(
            this, [this, monitors]() { emit monitorsDetected(monitors); }, Qt::QueuedConnection);
    }));
}

std::optional<uint32_t> MonitorManager::readCachedDdcBrightness(uint32_t bus) {
    QFile file(QStringLiteral("/dev/shm/ddc_brightness_%1").arg(bus));
    if (file.open(QIODevice::ReadOnly)) {
        const QString s = QString::fromUtf8(file.readAll()).trimmed();
        bool ok = false;
        const uint32_t val = s.toUInt(&ok);
        if (ok) {
            return std::clamp(val, 0u, 100u);
        }
    }
    return std::nullopt;
}

std::optional<uint32_t> MonitorManager::queryDdcBrightnessSync(uint32_t bus) {
    QProcess proc;
    proc.start(QStringLiteral("ddcutil"),
               {QStringLiteral("getvcp"), QStringLiteral("10"),
                QStringLiteral("--bus"), QString::number(bus),
                QStringLiteral("--sleep-multiplier"), QStringLiteral(".1")});
    if (!proc.waitForFinished(10000) || proc.exitStatus() != QProcess::NormalExit ||
        proc.exitCode() != 0) {
        return std::nullopt;
    }

    const QString text = QString::fromUtf8(proc.readAllStandardOutput());
    const int pos = text.indexOf(QStringLiteral("current value ="));
    if (pos >= 0) {
        const QString after = text.mid(pos + static_cast<int>(std::strlen("current value =")));
        QString numStr;
        for (const QChar c : after) {
            if (c.isSpace() && numStr.isEmpty()) {
                continue;
            }
            if (c.isDigit()) {
                numStr.append(c);
            } else {
                break;
            }
        }
        bool ok = false;
        const uint32_t val = numStr.toUInt(&ok);
        if (ok) {
            return std::clamp(val, 0u, 100u);
        }
    }

    return std::nullopt;
}

std::optional<QList<QPair<uint32_t, QString>>> MonitorManager::loadDdcCacheOpt() {
    QFile file(QString::fromUtf8(DDC_LIST_CACHE));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }

    QList<QPair<uint32_t, QString>> list;
    const QString contents = QString::fromUtf8(file.readAll());
    file.close();

    const QStringList lines = contents.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const int tabPos = line.indexOf(QLatin1Char('\t'));
        if (tabPos < 0) {
            continue;
        }
        bool ok = false;
        const uint32_t bus = line.left(tabPos).trimmed().toUInt(&ok);
        if (!ok) {
            continue;
        }
        QString name = line.mid(tabPos + 1).trimmed();
        if (name.isEmpty()) {
            name = QStringLiteral("Display %1").arg(bus);
        }
        list.append({bus, name});
    }

    return list;
}

void MonitorManager::saveDdcCache(const QList<QPair<uint32_t, QString>> &list) {
    QString content;
    for (const auto &item : list) {
        QString cleanName = item.second;
        cleanName.replace(QLatin1Char('\t'), QLatin1Char(' '));
        content.append(QStringLiteral("%1\t%2\n").arg(item.first).arg(cleanName.trimmed()));
    }

    QFile file(QString::fromUtf8(DDC_LIST_CACHE));
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        file.write(content.toUtf8());
    }
}

std::optional<QList<QPair<uint32_t, QString>>> MonitorManager::tryDetectDdcList() {
    QProcess proc;
    proc.start(QStringLiteral("ddcutil"), {QStringLiteral("detect"), QStringLiteral("--brief")});
    if (!proc.waitForFinished(15000) || proc.exitStatus() != QProcess::NormalExit) {
        return std::nullopt;
    }

    const QString text = QString::fromUtf8(proc.readAllStandardOutput());
    if (text.trimmed().isEmpty()) {
        return std::nullopt;
    }

    const auto list = parseDdcutilDetectBrief(text);
    if (list.isEmpty()) {
        return std::nullopt;
    }
    return list;
}

QList<MonitorInfo> MonitorManager::detectMonitorsSync() {
    return detectMonitors();
}

QList<MonitorInfo> MonitorManager::detectMonitors() {
    QList<MonitorInfo> monitors;

    std::vector<DrmConnectorInfo> drmConnectors;
    const QDir drmDir(QStringLiteral("/sys/class/drm"));
    const QStringList drmEntries = drmDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &cardName : drmEntries) {
        if (cardName.startsWith(QStringLiteral("card")) && cardName.contains(QLatin1Char('-'))) {
            const int dash = cardName.indexOf(QLatin1Char('-'));
            const QString connName = dash >= 0 ? cardName.mid(dash + 1) : cardName;
            const bool isInternal = connName.startsWith(QStringLiteral("eDP")) ||
                                    connName.startsWith(QStringLiteral("LVDS")) ||
                                    connName.startsWith(QStringLiteral("DSI"));

            const QString statusPath = QStringLiteral("/sys/class/drm/%1/status").arg(cardName);
            QFile statusFile(statusPath);
            QString status;
            if (statusFile.open(QIODevice::ReadOnly)) {
                status = QString::fromUtf8(statusFile.readAll()).trimmed();
            }
            const bool connected = (status == QStringLiteral("connected"));

            const QString enabledPath = QStringLiteral("/sys/class/drm/%1/enabled").arg(cardName);
            QFile enabledFile(enabledPath);
            QString enabledStr;
            if (enabledFile.open(QIODevice::ReadOnly)) {
                enabledStr = QString::fromUtf8(enabledFile.readAll()).trimmed();
            }
            const bool active = connected && (enabledStr != QStringLiteral("disabled"));

            std::optional<QString> modelName;
            if (connected) {
                const QString edidPath = QStringLiteral("/sys/class/drm/%1/edid").arg(cardName);
                QFile edidFile(edidPath);
                if (edidFile.open(QIODevice::ReadOnly)) {
                    modelName = parseEdidModelName(edidFile.readAll());
                }
            }

            drmConnectors.push_back({connName, isInternal, active, modelName});
        }
    }

    const auto cached = loadDdcCacheOpt();
    QList<QPair<uint32_t, QString>> ddcList = cached.value_or(QList<QPair<uint32_t, QString>>{});

    const QFileInfo cacheInfo(QString::fromUtf8(DDC_LIST_CACHE));
    const bool cacheFresh = cached.has_value() && cacheInfo.exists() &&
                            cacheInfo.lastModified().secsTo(QDateTime::currentDateTime()) < DDC_CACHE_TTL_SECS;

    if (!cached.has_value()) {
        if (!s_ddcDetectRunning.exchange(true)) {
            if (auto list = tryDetectDdcList()) {
                saveDdcCache(*list);
                ddcList = *list;
            } else {
                saveDdcCache({});
            }
            s_ddcDetectRunning.store(false);
        }
    } else if (!cacheFresh) {
        if (!s_ddcDetectRunning.exchange(true)) {
            m_pool.start(QRunnable::create([ddcList]() {
                if (auto list = tryDetectDdcList()) {
                    saveDdcCache(*list);
                } else {
                    saveDdcCache(ddcList);
                }
                s_ddcDetectRunning.store(false);
            }));
        }
    }

    if (auto best = findBestBacklightDevice()) {
        const auto &[devName, curB, maxB] = *best;

        auto internalActiveIt = std::find_if(drmConnectors.begin(), drmConnectors.end(),
                                             [](const DrmConnectorInfo &c) { return c.isInternal && c.active; });

        QString chosenName;
        bool isInternalMon = true;

        if (internalActiveIt != drmConnectors.end()) {
            chosenName = internalActiveIt->modelName.value_or(QStringLiteral("Internal"));
            isInternalMon = true;
        } else {
            auto nonDdcExtIt = std::find_if(drmConnectors.begin(), drmConnectors.end(),
                                            [&ddcList](const DrmConnectorInfo &c) {
                                                if (!c.active || c.isInternal) return false;
                                                for (const auto &item : ddcList) {
                                                    if (c.modelName.has_value() &&
                                                        (*c.modelName == item.second ||
                                                         item.second.contains(*c.modelName) ||
                                                         c.modelName->contains(item.second))) {
                                                        return false;
                                                    }
                                                }
                                                return true;
                                            });

            if (nonDdcExtIt != drmConnectors.end()) {
                chosenName = nonDdcExtIt->modelName.value_or(nonDdcExtIt->name);
                isInternalMon = false;
            } else {
                auto anyActiveIt = std::find_if(drmConnectors.begin(), drmConnectors.end(),
                                                [](const DrmConnectorInfo &c) { return c.active; });
                if (anyActiveIt != drmConnectors.end()) {
                    chosenName = anyActiveIt->modelName.value_or(anyActiveIt->name);
                    isInternalMon = anyActiveIt->isInternal;
                } else {
                    chosenName = QStringLiteral("Internal");
                    isInternalMon = true;
                }
            }
        }

        const uint32_t pct = std::clamp(static_cast<uint32_t>(std::round((curB / static_cast<double>(maxB)) * 100.0)),
                                        0u, 100u);

        MonitorInfo mon;
        mon.id = QStringLiteral("backlight_%1").arg(devName);
        mon.name = chosenName;
        mon.icon = isInternalMon ? "" : "󰍹";
        mon.brightness = pct;
        mon.monitorType = MonitorType::InternalBacklight;
        mon.backlightDevice = devName;
        mon.maxBrightness = maxB;
        mon.lastCommandSent = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        mon.pendingBrightness.reset();
        monitors.append(mon);
    }

    for (const auto &item : ddcList) {
        const uint32_t bus = item.first;
        const QString name = item.second;

        bool duplicate = false;
        for (const auto &m : monitors) {
            if (m.name == name) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }

        const auto cachedBrightness = readCachedDdcBrightness(bus);
        const uint32_t curVal = cachedBrightness.value_or(50u);

        if (!cachedBrightness.has_value()) {
            m_pool.start(QRunnable::create([this, bus]() {
                if (auto val = queryDdcBrightnessSync(bus)) {
                    QFile file(QStringLiteral("/dev/shm/ddc_brightness_%1").arg(bus));
                    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        file.write(QByteArray::number(*val));
                    }
                    QMetaObject::invokeMethod(this, [this, bus, v = *val]() {
                        emit brightnessQueried(bus, v);
                    });
                }
            }));
        }

        MonitorInfo mon;
        mon.id = QStringLiteral("ddc_%1").arg(bus);
        mon.name = name;
        mon.icon = "󰍹";
        mon.brightness = curVal;
        mon.monitorType = MonitorType::Ddc;
        mon.ddcBus = bus;
        mon.lastCommandSent = std::chrono::steady_clock::now() - std::chrono::seconds(10);
        mon.pendingBrightness.reset();
        monitors.append(mon);
    }

    return monitors;
}

bool MonitorManager::reconcileDdcMonitors(QList<MonitorInfo> &monitors,
                                         const QList<QPair<uint32_t, QString>> &desired) {
    QStringList oldIds;
    for (const auto &m : monitors) {
        oldIds.append(m.id);
    }

    QList<MonitorInfo> newMonitors;
    for (const auto &m : monitors) {
        if (m.monitorType == MonitorType::InternalBacklight) {
            newMonitors.append(m);
        }
    }

    bool nameChanged = false;
    std::vector<uint32_t> seenBuses;

    for (const auto &item : desired) {
        const uint32_t bus = item.first;
        const QString name = item.second;

        if (std::find(seenBuses.begin(), seenBuses.end(), bus) != seenBuses.end()) {
            continue;
        }
        seenBuses.push_back(bus);

        bool internalCollides = false;
        for (const auto &m : newMonitors) {
            if (m.monitorType == MonitorType::InternalBacklight && m.name == name) {
                internalCollides = true;
                break;
            }
        }
        if (internalCollides) {
            continue;
        }

        const QString id = QStringLiteral("ddc_%1").arg(bus);
        auto existingIt = std::find_if(monitors.begin(), monitors.end(),
                                       [&id](const MonitorInfo &m) { return m.id == id; });

        if (existingIt != monitors.end()) {
            MonitorInfo m = *existingIt;
            if (m.name != name) {
                m.name = name;
                nameChanged = true;
            }
            newMonitors.append(m);
        } else {
            const auto cachedBrightness = readCachedDdcBrightness(bus);
            const uint32_t curVal = cachedBrightness.value_or(50u);

            if (!cachedBrightness.has_value()) {
                m_pool.start(QRunnable::create([this, bus]() {
                    if (auto val = queryDdcBrightnessSync(bus)) {
                        QFile file(QStringLiteral("/dev/shm/ddc_brightness_%1").arg(bus));
                        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                            file.write(QByteArray::number(*val));
                        }
                        QMetaObject::invokeMethod(this, [this, bus, v = *val]() {
                            emit brightnessQueried(bus, v);
                        });
                    }
                }));
            }

            MonitorInfo mon;
            mon.id = id;
            mon.name = name;
            mon.icon = "󰍹";
            mon.brightness = curVal;
            mon.monitorType = MonitorType::Ddc;
            mon.ddcBus = bus;
            mon.lastCommandSent = std::chrono::steady_clock::now() - std::chrono::seconds(10);
            mon.pendingBrightness.reset();
            newMonitors.append(mon);
        }
    }

    QStringList newIds;
    for (const auto &m : newMonitors) {
        newIds.append(m.id);
    }

    const bool changed = nameChanged || (oldIds != newIds);
    if (changed) {
        monitors = newMonitors;
    }
    return changed;
}

void MonitorManager::applyBrightness(MonitorInfo &mon, uint32_t percent) {
    mon.brightness = percent;
    const auto now = std::chrono::steady_clock::now();
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - mon.lastCommandSent).count();

    if (mon.monitorType == MonitorType::InternalBacklight) {
        const QString dev = mon.backlightDevice;
        const uint32_t maxB = mon.maxBrightness;
        mon.lastCommandSent = now;
        mon.pendingBrightness.reset();
        m_pool.start(QRunnable::create([dev, maxB, percent]() {
            setInternalBrightness(dev, maxB, percent);
        }));
    } else {
        const uint32_t bus = mon.ddcBus;
        QFile file(QStringLiteral("/dev/shm/ddc_brightness_%1").arg(bus));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(QByteArray::number(percent));
        }

        if (elapsed >= static_cast<int64_t>(DDC_MIN_INTERVAL_MS)) {
            mon.lastCommandSent = now;
            mon.pendingBrightness.reset();
            m_pool.start(QRunnable::create([bus, percent]() {
                setDdcBrightness(bus, percent);
            }));
        } else {
            mon.pendingBrightness = percent;
        }
    }
}

void MonitorManager::flushPending(QList<MonitorInfo> &monitors) {
    const auto now = std::chrono::steady_clock::now();
    for (auto &mon : monitors) {
        if (mon.pendingBrightness.has_value()) {
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - mon.lastCommandSent).count();
            if (elapsed >= static_cast<int64_t>(DDC_MIN_INTERVAL_MS)) {
                if (mon.monitorType == MonitorType::Ddc) {
                    const uint32_t bus = mon.ddcBus;
                    const uint32_t pending = *mon.pendingBrightness;
                    mon.pendingBrightness.reset();
                    mon.lastCommandSent = now;
                    m_pool.start(QRunnable::create([bus, pending]() {
                        setDdcBrightness(bus, pending);
                    }));
                } else {
                    mon.pendingBrightness.reset();
                }
            }
        }
    }
}

void MonitorManager::setInternalBrightness(const QString &device, uint32_t maxBrightness, uint32_t pct) {
    const uint64_t rawVal = static_cast<uint64_t>(std::round((pct / 100.0) * maxBrightness));
    const QString pctStr = QString::number(pct) + QStringLiteral("%");

    int64_t kdeVal = pct * 100;
    QProcess kdeProc;
    kdeProc.start(QStringLiteral("busctl"),
                  {QStringLiteral("--user"), QStringLiteral("call"),
                   QStringLiteral("org.kde.Solid.PowerManagement"),
                   QStringLiteral("/org/kde/Solid/PowerManagement/Actions/BrightnessControl"),
                   QStringLiteral("org.kde.Solid.PowerManagement.Actions.BrightnessControl"),
                   QStringLiteral("brightnessMax")});
    if (kdeProc.waitForFinished(500) && kdeProc.exitStatus() == QProcess::NormalExit) {
        const QString out = QString::fromUtf8(kdeProc.readAllStandardOutput());
        const QStringList parts = out.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (parts.size() >= 2) {
            bool ok = false;
            const uint64_t maxKde = parts[1].toULongLong(&ok);
            if (ok && maxKde > 0) {
                kdeVal = static_cast<int64_t>(std::round((pct / 100.0) * maxKde));
            }
        }
    }

    QProcess::execute(QStringLiteral("busctl"),
                      {QStringLiteral("--user"), QStringLiteral("call"),
                       QStringLiteral("org.kde.Solid.PowerManagement"),
                       QStringLiteral("/org/kde/Solid/PowerManagement/Actions/BrightnessControl"),
                       QStringLiteral("org.kde.Solid.PowerManagement.Actions.BrightnessControl"),
                       QStringLiteral("setBrightness"), QStringLiteral("i"),
                       QString::number(kdeVal)});
    QProcess::execute(QStringLiteral("qdbus6"),
                      {QStringLiteral("org.kde.Solid.PowerManagement"),
                       QStringLiteral("/org/kde/Solid/PowerManagement/Actions/BrightnessControl"),
                       QStringLiteral("org.kde.Solid.PowerManagement.Actions.BrightnessControl.setBrightness"),
                       QString::number(kdeVal)});
    QProcess::execute(QStringLiteral("qdbus"),
                      {QStringLiteral("org.kde.Solid.PowerManagement"),
                       QStringLiteral("/org/kde/Solid/PowerManagement/Actions/BrightnessControl"),
                       QStringLiteral("org.kde.Solid.PowerManagement.Actions.BrightnessControl.setBrightness"),
                       QString::number(kdeVal)});

    const QString screenBVal = QString::number(pct * 100);
    for (const char *disp : {"display0", "display1"}) {
        QProcess::execute(QStringLiteral("busctl"),
                          {QStringLiteral("--user"), QStringLiteral("call"),
                           QStringLiteral("org.kde.ScreenBrightness"),
                           QStringLiteral("/org/kde/ScreenBrightness/%1").arg(disp),
                           QStringLiteral("org.kde.ScreenBrightness.Display"),
                           QStringLiteral("SetBrightness"), QStringLiteral("iu"),
                           screenBVal, QStringLiteral("0")});
        QProcess::execute(QStringLiteral("qdbus6"),
                          {QStringLiteral("org.kde.ScreenBrightness"),
                           QStringLiteral("/org/kde/ScreenBrightness/%1").arg(disp),
                           QStringLiteral("org.kde.ScreenBrightness.Display.SetBrightness"),
                           screenBVal, QStringLiteral("0")});
    }

    QProcess::execute(QStringLiteral("busctl"),
                      {QStringLiteral("--timeout=1"), QStringLiteral("call"),
                       QStringLiteral("org.freedesktop.login1"),
                       QStringLiteral("/org/freedesktop/login1/session/self"),
                       QStringLiteral("org.freedesktop.login1.Session"),
                       QStringLiteral("SetBrightness"), QStringLiteral("ssu"),
                       QStringLiteral("backlight"), device, QString::number(rawVal)});
    QProcess::execute(QStringLiteral("busctl"),
                      {QStringLiteral("--timeout=1"), QStringLiteral("call"),
                       QStringLiteral("org.freedesktop.login1"),
                       QStringLiteral("/org/freedesktop/login1/session/auto"),
                       QStringLiteral("org.freedesktop.login1.Session"),
                       QStringLiteral("SetBrightness"), QStringLiteral("ssu"),
                       QStringLiteral("backlight"), device, QString::number(rawVal)});

    QProcess::execute(QStringLiteral("brightnessctl"), {QStringLiteral("-d"), device, QStringLiteral("set"), pctStr});
    QProcess::execute(QStringLiteral("brightnessctl"), {QStringLiteral("set"), pctStr});
    QProcess::execute(QStringLiteral("light"),
                      {QStringLiteral("-s"), QStringLiteral("sysfs/backlight/%1").arg(device),
                       QStringLiteral("-S"), QString::number(pct)});
    QProcess::execute(QStringLiteral("light"), {QStringLiteral("-S"), QString::number(pct)});

    const QDir backlightDir(QStringLiteral("/sys/class/backlight"));
    for (const QString &entry : backlightDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString maxPath = QStringLiteral("/sys/class/backlight/%1/max_brightness").arg(entry);
        const QString curPath = QStringLiteral("/sys/class/backlight/%1/brightness").arg(entry);
        QFile maxFile(maxPath);
        if (maxFile.open(QIODevice::ReadOnly)) {
            bool ok = false;
            const uint64_t mb = QString::fromUtf8(maxFile.readAll()).trimmed().toULongLong(&ok);
            if (ok && mb > 0) {
                const uint64_t v = static_cast<uint64_t>(std::round((pct / 100.0) * mb));
                QFile curFile(curPath);
                if (curFile.open(QIODevice::WriteOnly)) {
                    curFile.write(QByteArray::number(v));
                }
                QProcess::execute(QStringLiteral("brightnessctl"),
                                  {QStringLiteral("-d"), entry, QStringLiteral("set"), pctStr});
                QProcess::execute(QStringLiteral("busctl"),
                                  {QStringLiteral("--timeout=1"), QStringLiteral("call"),
                                   QStringLiteral("org.freedesktop.login1"),
                                   QStringLiteral("/org/freedesktop/login1/session/self"),
                                   QStringLiteral("org.freedesktop.login1.Session"),
                                   QStringLiteral("SetBrightness"), QStringLiteral("ssu"),
                                   QStringLiteral("backlight"), entry, QString::number(v)});
            }
        }
    }
}

void MonitorManager::setDdcBrightness(uint32_t bus, uint32_t percent) {
    QProcess::execute(QStringLiteral("ddcutil"),
                      {QStringLiteral("setvcp"), QStringLiteral("10"),
                       QString::number(percent), QStringLiteral("--bus"),
                       QString::number(bus), QStringLiteral("--noverify"),
                       QStringLiteral("--sleep-multiplier"), QStringLiteral(".1")});
}

uint32_t MonitorManager::parseWlDimAlphaFromState(const QString &stateContent, bool dimmerRunning) {
    if (!dimmerRunning) {
        return 100u;
    }

    double alpha = 0.25;
    static const QRegularExpression alphaRegex(
        QStringLiteral(R"((?:^|[\s;])ALPHA=\"?([0-9]*\.?[0-9]+)\"?)"));
    const QRegularExpressionMatch match = alphaRegex.match(stateContent);
    if (match.hasMatch()) {
        bool ok = false;
        const double parsed = match.captured(1).toDouble(&ok);
        if (ok) {
            alpha = parsed;
        }
    }

    alpha = std::clamp(alpha, 0.0, 0.90);
    const uint32_t pct = static_cast<uint32_t>(std::round((1.0 - alpha) * 100.0));
    return std::clamp(pct, 10u, 100u);
}

QString MonitorManager::wlDimAlphaArg(uint32_t brightnessPercent) {
    const uint32_t clamped = std::clamp(brightnessPercent, 10u, 100u);
    if (clamped >= 100u) {
        return {};
    }
    const double alpha = std::clamp((100.0 - static_cast<double>(clamped)) / 100.0, 0.01, 0.90);
    return QString::number(alpha, 'f', 2);
}

uint32_t MonitorManager::readWlDimBrightness() {
    bool running = false;
    const QDir procDir(QStringLiteral("/proc"));
    const QStringList entries = procDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool ok = false;
        entry.toUInt(&ok);
        if (!ok) {
            continue;
        }
        QFile comm(QStringLiteral("/proc/%1/comm").arg(entry));
        if (comm.open(QIODevice::ReadOnly)) {
            if (QString::fromUtf8(comm.readAll()).trimmed() == QStringLiteral("wl-dimmer")) {
                running = true;
                break;
            }
        }
    }

    if (!running) {
        return 100u;
    }

    QString configHome = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (configHome.isEmpty()) {
        configHome = QDir::homePath() + QStringLiteral("/.config");
    }
    QFile stateFile(configHome + QStringLiteral("/wl-dimmer/state"));
    QString content;
    if (stateFile.open(QIODevice::ReadOnly)) {
        content = QString::fromUtf8(stateFile.readAll());
    }
    return parseWlDimAlphaFromState(content, running);
}

void MonitorManager::applyWlDim(uint32_t brightnessPercent) {
    m_pendingWlDim = std::clamp(brightnessPercent, 10u, 100u);
    m_wlDimTimer.start(50);
}

void MonitorManager::flushWlDim() {
    m_wlDimTimer.stop();
    if (!m_pendingWlDim.has_value() || m_wlDimInFlight) {
        return;
    }

    const uint32_t pct = *m_pendingWlDim;
    m_pendingWlDim.reset();
    m_wlDimInFlight = true;

    const QString alphaArg = wlDimAlphaArg(pct);
    m_pool.start(QRunnable::create([this, alphaArg]() {
        if (alphaArg.isEmpty()) {
            QProcess::execute(QStringLiteral("wl-dim"), {QStringLiteral("stop")});
        } else {
            QProcess::execute(QStringLiteral("wl-dim"), {QStringLiteral("-a"), alphaArg});
        }
        QMetaObject::invokeMethod(
            this,
            [this]() {
                m_wlDimInFlight = false;
                if (m_pendingWlDim.has_value() && !m_wlDimTimer.isActive()) {
                    flushWlDim();
                }
            },
            Qt::QueuedConnection);
    }));
}
