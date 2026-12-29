/*
 * Copyright 2015  Martin Kotelnik <clearmartin@seznam.cz>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http: //www.gnu.org/licenses/>.
 */
// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick 2.15
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.plasma5support as Plasma5Support
import CommonUi 1.0 as UI
import Watchers.Native 1.0 as Native
import "providers"
import "../code/data-loader.js" as DataLoader
import "../code/config-utils.js" as ConfigUtils
import "../code/icons.js" as IconTools
import "../code/unit-utils.js" as UnitUtils
import "../code/timezoneData.js" as TZ

// The widget reads dozens of keys from Plasmoid.configuration, a dynamic
// KConfig property map that qmllint cannot enumerate at analysis time.
// qmllint disable missing-property
PlasmoidItem {
    id: main
    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground

    Native.NativeJsonStore {
        id: jsonStore
    }

    WeatherCache {
        id: weatherCache
        cacheId: cacheData.plasmoidCacheId
        debugLogging: main.debugLogging
    }
    Plasma5Support.DataSource {
        id: dataSource
        engine: "time"
        connectedSources: ["Local"]
        interval: 0
    }
    FontLoader {
        source: "../fonts/weathericons-regular-webfont-2.0.11.ttf"
    }
    OpenMeteo {
        id: omProvider
    }
    MetNo {
        id: metnoProvider
    }
    OpenWeatherMap {
        id: owmProvider
    }
    property bool loadingDataComplete: false

    property Component fr: FullRepresentation { }
    property Component cr: CompactRepresentation { }
    property Component frInTray: FullRepresentationInTray { }
    property Component crInTray: CompactRepresentation { trayMode: true }

    compactRepresentation: inTray ? crInTray : cr
    fullRepresentation: inTray ? frInTray : fr

    preferredRepresentation: inTray ? undefined : onDesktop ? fullRepresentation : compactRepresentation

    property bool vertical: (plasmoid.formFactor === PlasmaCore.Types.Vertical)
    property bool onDesktop: (plasmoid.location === PlasmaCore.Types.Desktop || plasmoid.location === PlasmaCore.Types.Floating)

    toolTipTextFormat: Text.RichText

    property int mgAxisFontSize: plasmoid.configuration.mgAxisFontSize
    property int mgPressureFontSize: plasmoid.configuration.mgAxisFontSize
    property int mgHoursFontSize: plasmoid.configuration.mgHoursFontSize
    property int mgTrailingZeroesFontSize: plasmoid.configuration.mgTrailingZeroesFontSize

    property int widgetWidthInTray: plasmoid.configuration.widgetWidthInTray
    property int widgetHeightInTray: plasmoid.configuration.widgetHeightInTray
    property int hourSpanOm: plasmoid.configuration.hourSpanOm
    property int widgetWidth: plasmoid.configuration.widgetWidth
    property int widgetHeight: plasmoid.configuration.widgetHeight
    property int layoutType: plasmoid.configuration.layoutType
    property int widgetOrder: plasmoid.configuration.widgetOrder
    property int desktopMode: plasmoid.configuration.desktopMode
    property int iconSizeMode: plasmoid.configuration.iconSizeMode
    property int textSizeMode: plasmoid.configuration.textSizeMode
    property bool debugLogging: plasmoid.configuration.debugLogging
    property int inTrayActiveTimeoutSec: plasmoid.configuration.inTrayActiveTimeoutSec
    property string widgetFontName: (plasmoid.configuration.widgetFontName === "") ? UI.Theme.fontFamily : plasmoid.configuration.widgetFontName
    property int widgetFontSize: plasmoid.configuration.widgetFontSize
    property int temperatureType: plasmoid.configuration.temperatureType
    property int timezoneType: plasmoid.configuration.timezoneType
    property int pressureType: plasmoid.configuration.pressureType
    property int windSpeedType: plasmoid.configuration.windSpeedType
    property int precType: plasmoid.configuration.precType
    property bool twelveHourClockEnabled: Qt.locale().timeFormat(Locale.ShortFormat).toString().indexOf('AP') > -1
    property bool env_QML_XHR_ALLOW_FILE_READ: plasmoid.configuration.qml_XHR_ALLOW_FILE_READ
    property bool inTray: (plasmoid.containment.containmentType === 129) && ((plasmoid.formFactor === 2) || (plasmoid.formFactor === 3))
    readonly property string placesStr: plasmoid.configuration.places
    readonly property int cfgPlaceIndex: plasmoid.configuration.placeIndex
    readonly property string externalConfigPath: jsonStore.configPath("weather-widget", "config.json")
    property var externalConfigBaseline: ({})
    property bool externalConfigWritable: false
    property bool externalConfigReady: false

    property string fullRepresentationAlias
    property string iconNameStr
    property string temperatureStr
    property bool meteogramModelChanged: false
    property int nextDaysCount

    property var loadingData: ({
                                   loadingDatainProgress: false,
                                   loadingDataTimeoutMs: 15000,
                                   loadingXhrs: [],
                                   loadingError: false,
                                   lastloadingStartTime: 0,
                                   lastloadingSuccessTime: 0,
                                   failedAttemptCount: 0,
                                   requestSerial: 0
                               })
    property string lastReloadedText: "⬇ " + i18n("%1 ago", "?? min")

    property var cacheData: ({
                                 plasmoidCacheId: plasmoid.id,
                                 cacheKey: "",
                                 cacheMap: ({})
                             })

    property var currentPlace: ({
                                    alias: "",
                                    identifier: "",
                                    provider: "",
                                    providerId:"",
                                    timezoneID: 0,
                                    timezoneShortName: "",
                                    timezoneOffset: 0,
                                    creditLink: "",
                                    creditLabel: "",
                                    cacheID: "",
                                    nextReload: 0
                                })

    property int placesCount: 0
    property int currentPlaceIndex: -1
    property var placesModelList: []
    property var placeNames: []
    property var timerData: ({ reloadIntervalMin: 0, reloadIntervalMs: 0, nextReload: 0 })
    property bool useOnlineWeatherData: true

    property var currentWeatherModel
    ListModel { id: nextDaysModel }
    ListModel { id: meteogramModel }

    function dbgprint(msg) { if (debugLogging) print("[kate weatherWidget] " + msg) }
    function dbgprint2(msg) { if (debugLogging) { console.log("\n\n" + "*".repeat(msg.length + 4) + "\n* " + msg +" *\n" + "*".repeat(msg.length + 4)) } }

    function getLocalTimeZone() { return dataSource.data["Local"]["Timezone Abbreviation"] }

    function formatFullRepresentationTitle() {
        var title = fullRepresentationAlias
        if (!currentPlace.identifier)
            return UI.Theme.formatDevTitle(title)
        switch (timezoneType) {
            case 0:
                title += " (" + getLocalTimeZone() + ")"
                break
            case 1:
                title += " (" + i18n("UTC") + ")"
                break
            case 2:
                if (currentPlace.timezoneShortName === "")
                    currentPlace.timezoneShortName = "unknown"
                title += " (" + currentPlace.timezoneShortName + ")"
                break
            default:
                title += " (TBA)"
                break
        }
        return UI.Theme.formatDevTitle(title)
    }

    function dateNow() { return new Date().getTime() }

    function cancelPendingDataRequest() {
        loadingData.requestSerial = (loadingData.requestSerial || 0) + 1
        var xhrs = loadingData.loadingXhrs || []
        for (var i = 0; i < xhrs.length; ++i) {
            try {
                if (xhrs[i] && typeof xhrs[i].abort === "function")
                    xhrs[i].abort()
            } catch (error) {
                dbgprint("Could not abort weather request: " + error)
            }
        }
        loadingData.loadingXhrs = []
        loadingData.loadingDatainProgress = false
    }

    function applyTimezoneConfig() {
        let tzData = TZ.TZData[currentPlace.timezoneID] || { DSTData: [], TZName: "GMT", Offset: 0 }
        if (currentPlace.providerId !== "owm") {
            if (TZ.isDST(tzData.DSTData)) {
                currentPlace.timezoneShortName = tzData.DSTName
                currentPlace.timezoneOffset = parseInt(tzData.DSTOffset)
            } else {
                currentPlace.timezoneShortName = tzData.TZName
                currentPlace.timezoneOffset = parseInt(tzData.Offset)
            }
        }
    }

    function updateReloadInterval() {
        var minutes = Number(plasmoid.configuration.reloadIntervalMin)
        if (!isFinite(minutes) || minutes <= 0) minutes = 30
        timerData.reloadIntervalMin = minutes
        timerData.reloadIntervalMs = minutes * 60000
        if (currentPlace.identifier && !loadingData.loadingDatainProgress) {
            var now = dateNow()
            var due = loadingData.lastloadingSuccessTime > 0
                ? loadingData.lastloadingSuccessTime + timerData.reloadIntervalMs
                : now + timerData.reloadIntervalMs
            if (due < now) due = now
            if (due > now + timerData.reloadIntervalMs) due = now + timerData.reloadIntervalMs
            currentPlace.nextReload = due
        }
    }

    function setCurrentProviderAccordingId(providerId) {
        currentPlace.providerId = providerId
        if (providerId === "owm") return owmProvider
        if (providerId === "metno") return metnoProvider
        if (providerId === "om") return omProvider
    }

    function emptyWeatherModel() {
        return {
            temperature: -9999, iconName: 0, windDirection: 0, windSpeedMps: 0, pressureHpa: 0, humidity: 0, cloudiness: 0,
            sunRise: new Date("2000-01-01T00:00:00"), sunSet: new Date("2000-01-01T00:00:00"),
            sunRiseTime: "0:00", sunSetTime: "0:00", isDay: false,
            nearFutureWeather: { iconName: null, temperature: null }
        }
    }

    function updatePlacesState(places) {
        placesModelList = places
        placesCount = places.length
        var names = []
        for (var i = 0; i < places.length; i++) {
            names.push(places[i].placeAlias || places[i].placeIdentifier || "")
        }
        placeNames = names
    }

    function resetCurrentPlace() {
        cancelPendingDataRequest()
        currentWeatherModel = emptyWeatherModel()
        nextDaysModel.clear()
        meteogramModel.clear()
        currentPlace = {
            alias: "",
            identifier: "",
            provider: "",
            providerId: "",
            timezoneID: 0,
            timezoneShortName: "",
            timezoneOffset: 0,
            creditLink: "",
            creditLabel: "",
            cacheID: "",
            nextReload: 0
        }
        currentPlaceIndex = -1
        fullRepresentationAlias = i18n("No Location")
        iconNameStr = '\uf07b'
        temperatureStr = '--'
        loadingDataComplete = true
    }

    function persistCurrentLocation(placeObject) {
        if (!externalConfigWritable || !placeObject || !placeObject.placeAlias) return
        var current = { currentLocation: String(placeObject.placeAlias) }
        var res = jsonStore.saveConfig(externalConfigPath, current, externalConfigBaseline, 1)
        if (res && res.ok) {
            externalConfigBaseline = current
        } else if (res && res.error) {
            dbgprint("External config save error: " + res.error)
        }
    }

    function setPlaceIndex(targetIndex, persist) {
        cancelPendingDataRequest()
        currentWeatherModel = emptyWeatherModel()
        nextDaysModel.clear()
        meteogramModel.clear()

        var places = ConfigUtils.getPlacesArray()
        updatePlacesState(places)
        if (places.length === 0) {
            resetCurrentPlace()
            return
        }

        var placeIndex = parseInt(targetIndex)
        if (isNaN(placeIndex) || placeIndex > places.length - 1) placeIndex = 0
        if (placeIndex < 0) placeIndex = places.length - 1

        currentPlaceIndex = placeIndex
        plasmoid.configuration.placeIndex = placeIndex
        var placeObject = places[placeIndex]

        currentPlace.identifier = placeObject.placeIdentifier || ""
        currentPlace.alias = placeObject.placeAlias || ""
        currentPlace.timezoneID = (placeObject.timezoneID === undefined) ? -1 : parseInt(placeObject.timezoneID)
        currentPlace.providerId = placeObject.providerId || "om"
        currentPlace.provider = setCurrentProviderAccordingId(currentPlace.providerId)
        applyTimezoneConfig()

        fullRepresentationAlias = currentPlace.alias
        cacheData.cacheKey = DataLoader.generateCacheKey(currentPlace.identifier)
        currentPlace.cacheID = cacheData.cacheKey
        updateCompactItem()

        if (persist) {
            persistCurrentLocation(placeObject)
        }

        if (!loadFromCache()) loadDataFromInternet()
    }

    function setNextPlace(initial, direction) {
        if (direction === undefined) direction = "+"
        var places = ConfigUtils.getPlacesArray()
        updatePlacesState(places)
        if (places.length === 0) {
            resetCurrentPlace()
            return
        }
        var placeIndex = plasmoid.configuration.placeIndex
        if (!initial) (direction === "+") ? placeIndex++ : placeIndex--
        setPlaceIndex(placeIndex, !initial)
    }

    onPlacesStrChanged: {
        if (externalConfigReady) {
            var places = ConfigUtils.getPlacesArray()
            updatePlacesState(places)
            if (places.length === 0) {
                resetCurrentPlace()
                return
            }
            if (currentPlaceIndex < 0 || currentPlaceIndex >= places.length) {
                setPlaceIndex(0, false)
                return
            }
            var selected = places[currentPlaceIndex] || {}
            var selectedIdentifier = selected.placeIdentifier || ""
            var selectedProvider = selected.providerId || "om"
            var selectedAlias = selected.placeAlias || ""
            var selectedTimezone = (selected.timezoneID === undefined) ? -1 : parseInt(selected.timezoneID)
            if (selectedIdentifier !== currentPlace.identifier
                    || selectedProvider !== currentPlace.providerId
                    || selectedAlias !== currentPlace.alias
                    || selectedTimezone !== currentPlace.timezoneID) {
                setPlaceIndex(currentPlaceIndex, false)
            }
        }
    }

    onCfgPlaceIndexChanged: {
        if (externalConfigReady && cfgPlaceIndex !== currentPlaceIndex && placesCount > 0) {
            setPlaceIndex(cfgPlaceIndex, true)
        }
    }

    function loadDataFromInternet() {
        if (loadingData.loadingDatainProgress) return
        if (!currentPlace.identifier || !currentPlace.providerId) {
            loadingDataComplete = true
            return
        }
        loadingDataComplete = false
        loadingData.loadingDatainProgress = true
        loadingData.lastloadingStartTime = dateNow()
        currentPlace.provider = setCurrentProviderAccordingId(currentPlace.providerId)
        if (!currentPlace.provider) {
            loadingData.loadingDatainProgress = false
            loadingDataComplete = true
            currentPlace.nextReload = dateNow() + 60000
            return
        }
        currentPlace.creditLink = currentPlace.provider.getCreditLink(currentPlace.identifier)
        currentPlace.creditLabel = currentPlace.provider.getCreditLabel(currentPlace.identifier)
        const requestSerial = ++loadingData.requestSerial
        loadingData.loadingXhrs = currentPlace.provider.loadDataFromInternet(
                    function() {
                        if (requestSerial !== loadingData.requestSerial) return
                        dataLoadedFromInternet()
                    },
                    function() {
                        if (requestSerial !== loadingData.requestSerial) return
                        reloadDataFailureCallback()
                    },
                    { placeIdentifier: currentPlace.identifier, timezoneID: currentPlace.timezoneID }) || []
    }

    function dataLoadedFromInternet() {
        loadingData.loadingXhrs = []
        loadingData.lastloadingSuccessTime = dateNow()
        loadingData.loadingDatainProgress = false
        loadingDataComplete = true
        currentPlace.nextReload = dateNow() + timerData.reloadIntervalMs
        loadingData.failedAttemptCount = 0
        nextDaysCount = nextDaysModel.count
        updateLastReloadedText()
        updateCompactItem()
        refreshTooltipSubText()
        meteogramModelChanged = !meteogramModelChanged
        saveToCache()
    }

    function reloadDataFailureCallback() {
        loadingData.loadingXhrs = []
        loadingData.loadingDatainProgress = false
        loadingDataComplete = true
        loadingData.failedAttemptCount++
        loadFromCache()
        currentPlace.nextReload = dateNow() + 60000
    }

    function updateLastReloadedText() {
        if (loadingData.lastloadingSuccessTime > 0) {
            lastReloadedText = '⬇ ' + DataLoader.getLastReloadedTimeText(dateNow() - loadingData.lastloadingSuccessTime)
        }
    }

    function updateCompactItem(){
        let icon = currentWeatherModel.iconName
        iconNameStr = (icon > 0) ? IconTools.getIconCode(icon, currentPlace.providerId, currentWeatherModel.isDay) : '\uf07b'
        temperatureStr = -200 < currentWeatherModel.temperature && currentWeatherModel.temperature < 200 ? UnitUtils.getTemperatureNumberExt(currentWeatherModel.temperature, temperatureType) : '--'
    }

    function refreshTooltipSubText() {
        if (currentWeatherModel === undefined || !currentWeatherModel.nearFutureWeather
                || currentWeatherModel.nearFutureWeather.iconName === null) return
        var nearFutureWeather = currentWeatherModel.nearFutureWeather
        var futureWeatherIcon = IconTools.getIconCode(nearFutureWeather.iconName, currentPlace.providerId, (currentWeatherModel.isDay ? 1 : 0))
        var subText = "<br /><br />Wind: " + UnitUtils.getWindSpeedText(currentWeatherModel.windSpeedMps, windSpeedType)
        subText += "<br />" + UnitUtils.getPressureText(currentWeatherModel.pressureHpa, pressureType)
        subText += "<br />Hum: " + currentWeatherModel.humidity + "% | Cloud: " + currentWeatherModel.cloudiness + "%"
        toolTipMainText = currentPlace.alias
        toolTipSubText = lastReloadedText + subText
    }

    Connections {
        target: plasmoid.configuration
        function onReloadIntervalMinChanged() { main.updateReloadInterval() }
    }

    Component.onCompleted: {
        var loaded = jsonStore.loadConfig(externalConfigPath, {})
        var json = (loaded && loaded.ok && loaded.value) ? loaded.value : ({})
        externalConfigBaseline = (loaded && loaded.ok && loaded.baseline) ? loaded.baseline : ({})
        externalConfigWritable = loaded ? ((!loaded.exists) || (loaded.ok && loaded.storedRevision <= 1)) : false

        if (json.places && typeof json.places.length === "number" && json.places.length > 0) {
            var mappedPlaces = []
            for (var i = 0; i < json.places.length; i++) {
                var p = json.places[i]
                if (!p) continue
                var identifier = p.placeIdentifier
                if (!identifier && p.lat !== undefined && p.lon !== undefined) {
                    identifier = "latitude=" + p.lat + "&longitude=" + p.lon + "&altitude=0"
                }
                var alias = p.placeAlias || p.name || ""
                if (!identifier || !alias) continue
                mappedPlaces.push({
                    "providerId": p.providerId || "om",
                    "placeIdentifier": String(identifier),
                    "placeAlias": String(alias),
                    "timezoneID": p.timezoneID !== undefined ? parseInt(p.timezoneID) : 146
                })
            }
            if (mappedPlaces.length > 0) {
                plasmoid.configuration.places = JSON.stringify(mappedPlaces)
                var selectedIndex = -1
                if (typeof json.currentLocation === "string" && json.currentLocation.length > 0) {
                    for (var j = 0; j < mappedPlaces.length; j++) {
                        if (mappedPlaces[j].placeAlias === json.currentLocation ||
                            mappedPlaces[j].placeIdentifier === json.currentLocation) {
                            selectedIndex = j
                            break
                        }
                    }
                }
                if (selectedIndex < 0 && typeof json.placeIndex === "number" &&
                    isFinite(json.placeIndex) && Math.floor(json.placeIndex) === json.placeIndex &&
                    json.placeIndex >= 0 && json.placeIndex < mappedPlaces.length) {
                    selectedIndex = json.placeIndex
                }
                if (selectedIndex >= 0) {
                    plasmoid.configuration.placeIndex = selectedIndex
                }
            }
        } else if (loaded && !loaded.ok && loaded.exists) {
            dbgprint("External config load error: " + loaded.error)
        }

        updateReloadInterval()

        var cacheContent = weatherCache.readCache()
        if (cacheContent) {
            try { cacheData.cacheMap = JSON.parse(cacheContent) } catch (error) {}
        }
        cacheData.cacheMap = cacheData.cacheMap || {}
        externalConfigReady = true
        setNextPlace(true)
    }

    function loadFromCache() {
        if (!cacheData.cacheMap || !cacheData.cacheMap[cacheData.cacheKey]) return false
        var cached = cacheData.cacheMap[cacheData.cacheKey]
        if (!cached || cached[1] === undefined || cached[2] === undefined
                || cached[3] === undefined || cached[4] === undefined) return false
        var cachedPlace
        var cachedWeather
        var meteogramModelData
        var nextDaysModelData
        try {
            cachedPlace = JSON.parse(cached[1])
            cachedWeather = cached[2]
            meteogramModelData = JSON.parse(cached[3])
            nextDaysModelData = JSON.parse(cached[4])
            if (!cachedPlace || typeof cachedPlace !== "object"
                    || !cachedWeather || typeof cachedWeather !== "object"
                    || !Array.isArray(meteogramModelData) || !Array.isArray(nextDaysModelData))
                return false
            if (cachedPlace.providerId && currentPlace.providerId
                    && cachedPlace.providerId !== currentPlace.providerId)
                return false
        } catch (error) {
            dbgprint("Weather cache read failed: " + error)
            return false
        }

        var configuredAlias = currentPlace.alias
        var configuredIdentifier = currentPlace.identifier
        var configuredProviderId = currentPlace.providerId
        var configuredTimezoneID = currentPlace.timezoneID
        var configuredCacheID = currentPlace.cacheID
        currentPlace = Object.assign({}, cachedPlace, {
            alias: configuredAlias,
            identifier: configuredIdentifier,
            providerId: configuredProviderId,
            timezoneID: configuredTimezoneID,
            cacheID: configuredCacheID
        })
        var now = dateNow()
        if (!isFinite(currentPlace.nextReload) || currentPlace.nextReload <= 0)
            currentPlace.nextReload = now
        else if (currentPlace.nextReload > now + timerData.reloadIntervalMs * 2)
            currentPlace.nextReload = now
        applyTimezoneConfig()
        currentPlace.provider = setCurrentProviderAccordingId(currentPlace.providerId)
        currentWeatherModel = cachedWeather
        meteogramModel.clear()
        for (var i = 0; i < meteogramModelData.length; ++i) {
            meteogramModelData[i]['from'] = new Date(Date.parse(meteogramModelData[i]['from']))
            meteogramModelData[i]['to'] = new Date(Date.parse(meteogramModelData[i]['to']))
            meteogramModel.append(meteogramModelData[i])
        }
        nextDaysModel.clear()
        for (var j = 0; j < nextDaysModelData.length; ++j) nextDaysModel.append(nextDaysModelData[j])
        nextDaysCount = nextDaysModel.count
        loadingDataComplete = true
        loadingData.lastloadingSuccessTime = (currentPlace.nextReload > 0 && timerData.reloadIntervalMs > 0)
            ? Math.max(1, currentPlace.nextReload - timerData.reloadIntervalMs)
            : 0
        if (loadingData.lastloadingSuccessTime > 0) {
            updateLastReloadedText()
        } else {
            lastReloadedText = "⬇ " + i18n("%1 ago", "?? min")
        }
        updateCompactItem()
        refreshTooltipSubText()
        meteogramModelChanged = !meteogramModelChanged
        return true
    }

    function saveToCache() {
        var meteogramModelData = []
        for (var i = 0; i < meteogramModel.count; ++i) meteogramModelData.push(meteogramModel.get(i))
        var nextDayModelData = []
        for (var j = 0; j < nextDaysModel.count; ++j) nextDayModelData.push(nextDaysModel.get(j))
        var placeForCache = Object.assign({}, currentPlace)
        placeForCache.provider = ""
        let contentToCache = {1: JSON.stringify(placeForCache), 2: currentWeatherModel, 3: JSON.stringify(meteogramModelData), 4: JSON.stringify(nextDayModelData)}
        cacheData.cacheMap[currentPlace.cacheID] = contentToCache
        weatherCache.writeCache(JSON.stringify(cacheData.cacheMap))
    }

    Timer {
        interval: 10000; running: true; repeat: true
        onTriggered: {
            updateLastReloadedText()
            var now = dateNow()
            if (loadingData.loadingDatainProgress) {
                if (now > (loadingData.lastloadingStartTime + loadingData.loadingDataTimeoutMs)) {
                    cancelPendingDataRequest()
                    loadingData.failedAttemptCount++
                    loadingData.loadingDatainProgress = false
                    currentPlace.nextReload = now + (30000)
                    loadingDataComplete = true
                }
            } else if (currentPlace.identifier && now > currentPlace.nextReload) {
                loadDataFromInternet()
            }
        }
    }
}
