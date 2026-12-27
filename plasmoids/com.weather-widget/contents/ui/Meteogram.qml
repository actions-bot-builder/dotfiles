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
import QtQuick
import QtQuick.Window
import QtQml.Models
import Qt5Compat.GraphicalEffects
import QtQuick.Controls
import QtQuick.Layouts
import CommonUi 1.0 as UI
import "../code/unit-utils.js" as UnitUtils
import "../code/icons.js" as IconTools
import "../code/display-locale.js" as DisplayLocale

Item {
    id: meteogram

    property bool trayMode: false

    property int currentMinTemp: 0
    property int currentMaxTemp: 0

    // Both representations share the same forecast model and graph logic. Only
    // their natural size and compact graph styling differ.
    implicitWidth: trayMode ? main.widgetWidthInTray : main.widgetWidth
    implicitHeight: trayMode ? main.widgetHeightInTray : main.widgetHeight
    Layout.minimumWidth: 0
    Layout.minimumHeight: 0

    property int widgetWidth: trayMode ? main.widgetWidthInTray : main.widgetWidth
    property int widgetHeight: trayMode ? main.widgetHeightInTray : main.widgetHeight
    property int hourSpanOm: main.hourSpanOm
    readonly property int graphOffsetY: trayMode ? 24 : 21
    readonly property real temperatureLineWidth: 2
    readonly property real weatherIconCurvePadding: trayMode ? 6 : 8
    property var temperatureCurvePoints: []
    property int temperatureCurveRevision: 0

    property int imageWidth: Math.max(1, width - (labelWidth * 2))
    property int imageHeight: Math.max(1, height - (labelHeight * 1.75) - 24)
    property int labelWidth: textMetrics.width
    property int labelHeight: textMetrics.height
    property int graphAreaWidth: graphArea.width
    property int graphAreaHeight: graphArea.height

    property int mgAxisFontSize: main.mgAxisFontSize - (trayMode ? 2 : 0)
    property int mgPressureFontSize: main.mgAxisFontSize - (trayMode ? 2 : 0)
    property int mgHoursFontSize: main.mgHoursFontSize - (trayMode ? 1 : 0)
    property int mgTrailingZeroesFontSize: main.mgTrailingZeroesFontSize
    property bool trailingZeroesVisible: false
    property bool weeklyForecastVisible: plasmoid.configuration.weeklyForecastVisible

    property bool meteogramModelChanged: main.meteogramModelChanged

    property double temperatureYGridCount: 21
    property double temperatureIncrementDegrees: 0
    property double temperatureIncrementPixels: imageHeight / (temperatureYGridCount - 1)

    property int pressureSizeY: 101
    property int pressureMultiplier: Math.round((pressureSizeY - 1) / (temperatureYGridCount - 1))

    property int pressureOffsetY: -950
    property double pressureMultiplierY: imageHeight / (pressureSizeY - 1)

    property double currentMaxWind: 70

    property int dataArraySize: 2

    property bool textColorLight: true
    property color gridColor: UI.Theme.borderSubtle
    property color gridColorHighlight: Qt.rgba(UI.Theme.borderHover.r, UI.Theme.borderHover.g, UI.Theme.borderHover.b, 0.45)
    property color gridColorBrightHighlight: UI.Theme.border
    property color windColor: UI.Theme.success
    property color temperatureWarmColor: UI.Theme.danger
    property color temperatureColdColor: UI.Theme.accent
    property color rainColor: Qt.rgba(UI.Theme.meter.r, UI.Theme.meter.g, UI.Theme.meter.b, 0.78)


    property int precipitationFontPixelSize: trayMode ? 7 : 8
    property int precipitationHeightMultiplier: 15

    property double sampleWidth: graphArea.width / (meteogramModel.count - 1)

    property int temperatureType: main.temperatureType
    property int timezoneType: main.timezoneType
    property int pressureType: main.pressureType
    property int windSpeedType: main.windSpeedType
    property int precType: main.precType

    onMeteogramModelChangedChanged: {
        dbgprint2('METEOGRAM changed')
        buildMeteogramData()
        processMeteogramData()
        buildCurves()
    }

    // Resizing either view moves the samples and axes, so rebuild both curves
    // and the daily extrema overlay.
    onWidthChanged: rebuildCurvesForResize()
    onHeightChanged: rebuildCurvesForResize()

    function rebuildCurvesForResize() {
        if (meteogramModel.count > 0)
            buildCurves()
    }

    onWidgetWidthChanged: {
        if (main.loadingDataComplete === true) {
            dbgprint2(trayMode ? 'Meteogram width in tray changed' : 'Widget width changed')
            loadingData.failedAttemptCount = 0
            main.loadDataFromInternet()
        }
    }

    onWidgetHeightChanged: {
        if (main.loadingDataComplete === true) {
            dbgprint2(trayMode ? 'Meteogram height in tray changed' : 'Widget height changed')
            loadingData.failedAttemptCount = 0
            main.loadDataFromInternet()
        }
    }

    onHourSpanOmChanged: {
        if (main.loadingDataComplete === true) {
            dbgprint2('Hour Span changed')
            loadingData.failedAttemptCount = 0
            main.loadDataFromInternet()
        }
    }


    ListModel {
        id: verticalGridModel
    }
    ListModel {
        id: hourGridModel
    }
    ListModel {
        id: bufferGridModel
    }
    ListModel {
        id: actualWeatherModel
    }
    ListModel {
        id: nextDaysModel
    }
    ListModel {
        id: dailyExtremaModel
    }

    TextMetrics {
        id: textMetrics
        font.family: UI.Theme.fontFamily
        font.pixelSize: 11
        text: "999999"
    }

    FontMetrics {
        id: weatherIconFontMetrics
        font.family: 'weathericons'
        font.pixelSize: trayMode ? 12 : 14
    }

    Rectangle {
        id: graphArea
        width: imageWidth
        height: imageHeight
        anchors.top: meteogram.top
        anchors.topMargin: labelHeight + graphOffsetY
        anchors.left: meteogram.left
        anchors.leftMargin: labelWidth

        border.color: "transparent"
        color: "transparent"
    }

    Rectangle {
        id: bufferArea
        width: imageWidth
        height: imageHeight + 42
        anchors.top: meteogram.top
        anchors.topMargin: labelHeight
        anchors.left: meteogram.left
        anchors.leftMargin: labelWidth

        border.color: UI.Theme.border
        color: UI.Theme.surface
        radius: UI.Theme.smallRadius
    }

    ListView {
        id: horizontalLines
        model: verticalGridModel
        anchors.fill: graphArea
        anchors.topMargin: trayMode ? -38 : 0

        interactive: false
        snapMode: trayMode ? ListView.NoSnap : ListView.SnapToItem
        boundsBehavior: Flickable.StopAtBounds
        displayMarginBeginning: trayMode ? 48 : 1
        displayMarginEnd: trayMode ? 4 : 2

        property double gridItemHeight: graphArea.height / (temperatureYGridCount - 1)

        Component.onCompleted: {
            if (trayMode)
                positionViewAtBeginning()
        }

        delegate: Item {
            height: horizontalLines.gridItemHeight
            width: graphArea.width
            visible:  num % 2 === 0

            Rectangle {
                id: gridLine
                width: parent.width
                height: 1
                color: gridColor
            }
            Text {
                property int lineTemp: -temperatureIncrementDegrees + (temperatureYGridCount - num)
                text: UnitUtils.getTemperatureNumberExt(lineTemp, temperatureType)
                height: labelHeight
                width: labelWidth
                horizontalAlignment: Text.AlignRight
                anchors.top: gridLine.top
                anchors.topMargin: -labelHeight / 2
                anchors.left: gridLine.left
                anchors.leftMargin: -labelWidth - 6
                font.family: UI.Theme.fontFamily
                font.pixelSize: mgAxisFontSize
                color: trayMode && lineTemp === currentMaxTemp ? UI.Theme.danger
                    : trayMode && lineTemp === currentMinTemp ? UI.Theme.accent
                    : UI.Theme.text
            }
            Text {
                property double windVal: (currentMaxWind / (temperatureYGridCount - 1)) * (temperatureYGridCount - 1 - num)
                text: windVal.toFixed(1)
                height: labelHeight
                width: labelWidth
                anchors.top: gridLine.top
                anchors.topMargin: -labelHeight / 2
                anchors.left: gridLine.right
                anchors.leftMargin: 6
                horizontalAlignment: Text.AlignLeft
                font.family: UI.Theme.fontFamily
                font.pixelSize: mgAxisFontSize
                color: windColor
            }
        }
    }

    Text {
        text: "km/h"
        height: labelHeight
        width: labelWidth
        horizontalAlignment: Text.AlignLeft
        anchors.right: (graphArea.right)
        anchors.rightMargin: -labelWidth * 1.1
        font.family: UI.Theme.fontFamily
        font.pixelSize: mgAxisFontSize
        color: windColor
        anchors.top: bufferArea.top
        anchors.topMargin: trayMode ? 0 : -3
    }

    Text {
        text: temperatureType === 0 ? "°C" : temperatureType === 1 ? "°F" : "K"
        height: labelHeight
        width: labelWidth
        horizontalAlignment: Text.AlignRight
        anchors.left: graphArea.left
        anchors.leftMargin: -labelWidth * 1.15
        font.family: UI.Theme.fontFamily
        font.pixelSize: mgAxisFontSize
        color: UI.Theme.muted
        anchors.top: bufferArea.top
        anchors.topMargin: trayMode ? 0 : -3
    }

    ListView {
        id: hourGrid
        model: hourGridModel
        property double hourItemWidth: hourGridModel.count === 0 ? 0 : graphArea.width / (hourGridModel.count - 1)
        anchors.fill: bufferArea
        anchors.leftMargin: trayMode ? 1 : 0
        anchors.rightMargin: trayMode ? 1 : 0
        interactive: false
        orientation: ListView.Horizontal
        displayMarginEnd: trayMode ? 0 : 1

        delegate: Item {
            height: labelHeight
            width: hourGrid.hourItemWidth
            anchors.leftMargin: labelWidth

            property int hourFrom: dateFrom.getHours()
            property string hourFromStr: UnitUtils.getHourText(hourFrom, twelveHourClockEnabled)
            property string hourFromEnding: twelveHourClockEnabled ? UnitUtils.getAmOrPm(hourFrom) : '00'
            property bool dayBegins: hourFrom === 0
            property bool hourVisible: hourFrom % 2 === 0
            property bool textVisible: hourVisible && index < hourGridModel.count-1
            property int timePeriod: isDaytime ? 0 : 1

            property double precAvg: parseFloat(precipitationAvg) || 0

            property string precAvgStr: precipitationFormat(precAvg)

            Rectangle {
                id: verticalLine
                width: dayBegins ? 2 : 1
                height: bufferArea.height
                color: dayBegins ? gridColorHighlight : gridColor
                visible: hourVisible
                anchors.leftMargin: labelWidth
                anchors.top: parent.top
            }

            Text {
                id: hourText
                text: hourFromStr
                verticalAlignment: Text.AlignBottom
                horizontalAlignment: Text.AlignHCenter
                height: labelHeight
                width: hourGrid.hourItemWidth
                anchors.top: verticalLine.bottom
                anchors.topMargin: trayMode ? 1 : 2
                anchors.horizontalCenter: verticalLine.horizontalCenter
                font.family: UI.Theme.fontFamily
                font.pixelSize: mgHoursFontSize
                color: UI.Theme.text
                visible: textVisible
            }

            Text {
                text: hourFromEnding
                verticalAlignment: Text.AlignTop
                horizontalAlignment: Text.AlignLeft
                anchors.top: hourText.top
                anchors.left: hourText.right
                font.family: UI.Theme.fontFamily
                font.pixelSize: mgTrailingZeroesFontSize
                color: UI.Theme.muted
                visible: textVisible && trailingZeroesVisible
            }
            function precipitationFormat(precFloat) {
                if (precFloat >= 0.1) {
                    var result = Math.round(precFloat * 10) / 10
                    return String(result)
                }
                return ''
            }

            Item {
                id: humidityAnchor
                width: parent.width
                height: 20
                anchors.top: hourText.bottom
                anchors.left: hourText.left

                ToolTip {
                    id: windspeedhover
                    padding: 6
                    x: humidityAnchor.width + 6
                    y: (humidityAnchor.height / 2)
                    visible: false
                    readonly property string tipText: (index % 2 == 1) ? "Wind: " + (windSpeedMps * 3.6).toFixed(1) + " km/h | Hum: " + humidity + "%" : ""
                    contentItem: Text {
                        text: windspeedhover.tipText
                        textFormat: Text.PlainText
                        color: UI.Theme.text
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.smallFontSize
                    }
                    background: Rectangle {
                        color: UI.Theme.surface
                        border.width: 1
                        border.color: UI.Theme.border
                        radius: UI.Theme.smallRadius
                    }
                }

                Text {
                    id: humidityText
                    text: humidity + "%"
                    anchors.top: humidityAnchor.top
                    anchors.topMargin: 2
                    anchors.horizontalCenter: parent.horizontalCenter
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: mgTrailingZeroesFontSize + (trayMode ? 1 : 2)
                    color: UI.Theme.muted
                    visible: (index % 2 == 1) && (index < hourGridModel.count-1)
                }

                MouseArea {
                    anchors.fill: parent

                    onEntered: {
                        windspeedhover.visible = (windspeedhover.tipText.length > 0)
                    }

                    onExited: {
                        windspeedhover.visible = false
                    }
                }
            }
            Text {
                id: dayTest
                text: DisplayLocale.displayLocale().dayName(dateFrom.getDay(), Locale.LongFormat)
                height: labelHeight
                anchors.top: parent.top
                anchors.topMargin: -labelHeight
                anchors.left: parent.left
                anchors.leftMargin: parent.width / 2.5
                font.family: UI.Theme.fontFamily
                font.pixelSize: 11
                font.weight: Font.DemiBold
                color: UI.Theme.accent
                visible: trayMode
                    ? (dayBegins && (index < (hourGridModel.count - 12))) || ((index === 0) && (hourFrom < 15))
                    : (dayBegins && (index < (hourGridModel.count - 10))) || ((index === 0) && (hourFrom < 16))
            }

            Rectangle {
                id: precipitationMaxRect
                width: parent.width
                height: Math.min((precAvg * precipitationHeightMultiplier) + (precAvg > 0 && index < 2 ? (precipitationLabelLeft.height - 4) : 0), 90)
                color: rainColor
                anchors.left: verticalLine.left
                anchors.bottom: verticalLine.bottom
                anchors.bottomMargin: 1
                visible: index < (hourGridModel.count - 1)
            }

            Text {
                id: precipitationUnits
                width: parent.width
                text: precAvgStr
                verticalAlignment: Text.AlignBottom
                horizontalAlignment: Text.AlignHCenter
                anchors.bottom: precipitationMaxRect.top
                anchors.horizontalCenter: precipitationMaxRect.horizontalCenter
                font.family: UI.Theme.fontFamily
                font.pixelSize: precipitationFontPixelSize
                color: UI.Theme.accent
            }

            Text {
                id: weatherTypeIcon
                font.pixelSize: weatherIconFontMetrics.font.pixelSize
                width: parent.width
                readonly property string iconGlyph: (differenceHours === 1 && textVisible) || index === hourGridModel.count - 1 || index === 0 || iconName === ''
                    ? ''
                    : IconTools.getIconCode(iconName, currentPlace.providerId, timePeriod)
                readonly property real iconLeftOffset: currentPlace.providerId === 'om' ? -4 : -8
                readonly property real fallbackCurveY: (temperatureYGridCount - (temperature + temperatureIncrementDegrees)) * temperatureIncrementPixels
                readonly property real curveTopY: {
                    void(meteogram.temperatureCurveRevision)
                    if (iconGlyph.length === 0 || hourGridModel.count <= 1)
                        return fallbackCurveY - meteogram.temperatureLineWidth / 2
                    var xStart = (trayMode ? 1 : 0) + index * hourGrid.hourItemWidth + iconLeftOffset
                    var xEnd = xStart + IconTools.getIconWidthEm(iconGlyph) * font.pixelSize
                    var sampled = IconTools.curveTopYForSpan(meteogram.temperatureCurvePoints, xStart, xEnd, meteogram.temperatureLineWidth / 2)
                    return sampled === null ? fallbackCurveY - meteogram.temperatureLineWidth / 2 : sampled
                }
                anchors.top: parent.top
                anchors.topMargin: meteogram.graphOffsetY + IconTools.iconTopYAboveCurve(
                    curveTopY,
                    font.pixelSize,
                    weatherIconFontMetrics.ascent,
                    iconGlyph,
                    meteogram.weatherIconCurvePadding
                )
                anchors.left: verticalLine.left
                anchors.leftMargin: iconLeftOffset
                z: 999
                font.family: 'weathericons'
                color: UI.Theme.text
                text: iconGlyph
                visible: iconGlyph.length > 0 && iconGlyph !== "\uf07b" && (!trayMode || (y > 10 && y < graphArea.height))
            }
        }

        Item {
            id: precipitationLabelContainer
            anchors.left: hourGrid.left
            anchors.bottom: hourGrid.bottom
            anchors.bottomMargin: trayMode
                ? (precType === 1 ? precipitationLabelLeft.height + 1 : precipitationLabelLeft.height)
                : (precType === 1 ? precipitationLabelLeft.height - 1 : precipitationLabelLeft.height - 2)
            visible: trayMode ? precipitationLabelLeft.visible : false


            Rectangle {
                id: precipitationLabelRect
                width: trayMode
                    ? precipitationLabelLeft.width * (precType === 1 ? 1.8 : 1.3)
                    : precipitationLabelLeft.width + 4
                height: precType === 1 ? precipitationLabelLeft.height - 1 : precipitationLabelLeft.height - (trayMode ? 1 : 2)
                anchors.top: trayMode ? parent.top : undefined
                color: UI.Theme.meter
            }

            Text {
                id: precipitationLabelLeft
                text: precType === 1 ? "in" : "mm"
                anchors.horizontalCenter: trayMode ? undefined : precipitationLabelRect.horizontalCenter
                anchors.verticalCenter: trayMode ? undefined : precipitationLabelRect.verticalCenter
                anchors.left: trayMode ? precipitationLabelRect.left : undefined
                anchors.leftMargin: trayMode ? precipitationLabelRect.width / 9 : 0
                anchors.bottom: trayMode ? precipitationLabelRect.bottom : undefined
                anchors.bottomMargin: trayMode ? -1 : 0
                font.family: UI.Theme.fontFamily
                font.pixelSize: precipitationFontPixelSize
                color: UI.Theme.text
            }

            DropShadow {
                anchors.fill: precipitationLabelLeft
                radius: 3
                samples: 16
                spread: 0.8
                fast: true
                color: UI.Theme.pressed
                source: precipitationLabelLeft
                visible: precipitationLabelLeft.visible
            }
        }
    }

    Item {
        z: 1
        id: canvases
        anchors.fill: graphArea
        clip: false

        Canvas {
            id: meteogramCanvasWind
            anchors.fill: parent
            contextType: '2d'

            Path {
                id: windPath
                startX: 0
            }

            onPaint: {
                var ctx=getContext("2d")
                if (ctx !== null) {
                    ctx.clearRect(0, 0, width, height)
                    ctx.clearRect(0, 0, width, height)

                    ctx.strokeStyle = windColor
                    ctx.lineWidth = 1
                    ctx.path = windPath
                    ctx.stroke()
                }
            }
        }

        Canvas {
            id: meteogramCanvasWarmTemp
            anchors.fill: trayMode ? undefined : parent
            anchors.top: trayMode ? parent.top : undefined
            width: trayMode ? parent.width : undefined
            height: trayMode
                ? parent.height - temperatureIncrementPixels * (temperatureIncrementDegrees - 1)
                : undefined

            contextType: '2d'

            Path {
                id: temperaturePathWarm
                startX: 0
            }

            onPaint: {
                var ctx=getContext("2d")
                if (ctx !== null) {
                    ctx.clearRect(0, 0, width, height)

                    ctx.strokeStyle = temperatureWarmColor
                    ctx.lineWidth = meteogram.temperatureLineWidth
                    ctx.path = temperaturePathWarm
                    ctx.stroke()
                }
            }
        }

        Item {

            id: meteogramCanvasColdTempContainer
            anchors.fill: parent
            anchors.topMargin: meteogramCanvasWarmTemp.height
            clip: false

            Canvas {
                id: meteogramCanvasColdTemp
                anchors.fill: parent

                contextType: '2d'
                clip: false

                Path {
                    id: temperaturePathCold
                    startX: 0
                }

                onPaint: {
                    var ctx=getContext("2d")
                    if (ctx !== null) {
                        ctx.clearRect(0, 0, width, height)

                        ctx.strokeStyle = temperatureColdColor
                        ctx.lineWidth = meteogram.temperatureLineWidth
                        ctx.path = temperaturePathCold
                        ctx.stroke()
                    }
                }
            }
        }
    }

    // Overlay: daily min/max temperature labels on curve
    Repeater {
        model: dailyExtremaModel
        parent: canvases
        visible: !trayMode

        delegate: Text {
            x: model.xPos - width / 2
            y: model.yPos + 3
            text: UnitUtils.getTemperatureNumberExt(model.tempVal, temperatureType)
            font.family: UI.Theme.fontFamily
            font.pixelSize: 10
            font.bold: true
            color: UI.Theme.text
            z: 1000
        }
    }

    function repaintCanvas() {
        meteogramCanvasWarmTemp.requestPaint()
        meteogramCanvasColdTemp.requestPaint()
        meteogramCanvasWind.requestPaint()
    }

    function parseISOString(s) {
        var b = s.split(/\D+/)
        return new Date(Date.UTC(b[0], --b[1], b[2], b[3], b[4], b[5], b[6]))
    }

    function buildMeteogramData() {
        dbgprint2("buildMetogramData (meteogram)")
        var i = 0
        var precChecker = 0
        var precSum = 0
        const oneHourMs = 3600000
        hourGridModel.clear()

        let offset = 0
        const localData = dataSource.data["Local"]
        switch (main.timezoneType) {
            case (0):
                offset = localData && localData["timezoneOffset"] !== undefined
                    ? localData["timezoneOffset"] : currentPlace.timezoneOffset
                break;
            case (1):
                offset = 0
                break;
            case (2):
                offset = currentPlace.timezoneOffset
                break;
        }

        while (i < meteogramModel.count) {
            var obj = meteogramModel.get(i)
            var dateFrom = obj.from
            var dateTo = obj.to
            dateFrom.setMinutes(0)
            dateFrom.setSeconds(0)
            dateFrom.setMilliseconds(0)
            var differenceHours = Math.floor((dateTo.getTime() - dateFrom.getTime()) / oneHourMs)
            var differenceHoursMid = Math.ceil(differenceHours / 2) - 1
            var ws = obj.windSpeedMps
            var ap = obj.pressureHpa
            var airtmp = parseFloat(obj.temperature)
            var hum = obj.humidity
            var icon = obj.iconName
            var prec = precType === 1 ? (obj.precipitationAvg / 25.4) : obj.precipitationAvg

            for (var j = 0; j < differenceHours; j++) {
                var preparedDate = new Date(dateFrom.getTime() + (j * oneHourMs))
                hourGridModel.append({
                                         dateFrom: UnitUtils.convertDate(preparedDate, timezoneType, offset),
                                         iconName: j === differenceHoursMid ? icon : '',
                                         isDaytime: obj.isDaytime,
                                         temperature: airtmp,
                                         humidity: parseFloat(hum),
                                         precipitationAvg: parseFloat(prec / differenceHours).toFixed(1),
                                         precipitationPresent: true,
                                         canShowDay: true,
                                         canShowPrec: true,
                                         windSpeedMps: parseFloat(ws),
                                         pressureHpa: parseFloat(ap),
                                         differenceHours: differenceHours
                                     })
                precChecker = prec.toFixed(1) > 0 ? precChecker + 1 : precChecker
                if (precChecker > 0) {
                    precipitationLabelContainer.visible = true
                } else if (precChecker === 0) {
                    precipitationLabelContainer.visible = false
                }
            }
            i++

        }

    }

    function discardPathElements() {
        // Warm and cold share their elements, so collect them once, empty the
        // paths, and only then destroy: a rebuild would otherwise orphan every
        // previous element, and resizing rebuilds often.
        var paths = [temperaturePathWarm, temperaturePathCold, windPath]
        var stale = []
        for (var i = 0; i < paths.length; i++) {
            var elements = paths[i].pathElements
            for (var j = 0; j < elements.length; j++) {
                if (stale.indexOf(elements[j]) === -1) {
                    stale.push(elements[j])
                }
            }
            paths[i].pathElements = []
        }
        for (var k = 0; k < stale.length; k++) {
            stale[k].destroy()
        }
    }

    function buildCurves() {
        var newPathElements = []
        var newWindElements = []

        dailyExtremaModel.clear()

        if (meteogramModel.count === 0) {
            temperatureCurvePoints = []
            temperatureCurveRevision++
            discardPathElements()
            repaintCanvas()
            return
        }

        var curvePoints = []

        discardPathElements()

        // First pass: collect daily min/max indices
        var dayMap = {}
        var dayOrder = []
        for (var i = 0; i < meteogramModel.count; i++) {
            var dataObj = meteogramModel.get(i)
            var from = dataObj.from
            var dayKey = from.getFullYear() + '-' + from.getMonth() + '-' + from.getDate()
            if (!dayMap[dayKey]) {
                dayMap[dayKey] = { maxTemp: dataObj.temperature, maxIdx: i, minTemp: dataObj.temperature, minIdx: i }
                dayOrder.push(dayKey)
            } else {
                if (dataObj.temperature > dayMap[dayKey].maxTemp) {
                    dayMap[dayKey].maxTemp = dataObj.temperature
                    dayMap[dayKey].maxIdx = i
                }
                if (dataObj.temperature < dayMap[dayKey].minTemp) {
                    dayMap[dayKey].minTemp = dataObj.temperature
                    dayMap[dayKey].minIdx = i
                }
            }
        }

        for (var i = 0; i < meteogramModel.count; i++) {
            var dataObj = meteogramModel.get(i)

            var rawTempY = temperatureYGridCount - (dataObj.temperature + temperatureIncrementDegrees)
            var temperatureY = rawTempY * temperatureIncrementPixels
            var windKmh = dataObj.windSpeedMps * 3.6
            var windY = imageHeight - (windKmh / currentMaxWind) * imageHeight
            if (i === 0) {
                temperaturePathWarm.startY = temperatureY
                temperaturePathCold.startY = temperatureY
                windPath.startY = windY
            }
            var xPos = meteogramModel.count > 1 ? i * sampleWidth : 0
            curvePoints.push({ x: xPos, y: temperatureY })
            newPathElements.push(Qt.createQmlObject('import QtQuick 2.0; PathCurve { x: ' + xPos + '; y: ' + temperatureY + ' }', graphArea, "dynamicTemperature" + i))
            newWindElements.push(Qt.createQmlObject('import QtQuick 2.0; PathCurve { x: ' + xPos + '; y: ' + windY + ' }', graphArea, "dynamicWind" + i))
        }
        temperaturePathWarm.pathElements = newPathElements
        temperaturePathCold.pathElements = newPathElements
        windPath.pathElements = newWindElements
        temperatureCurvePoints = curvePoints
        temperatureCurveRevision++
        repaintCanvas()

        // Second pass: populate daily extrema overlay labels
        for (var d = 0; d < dayOrder.length; d++) {
            var key = dayOrder[d]
            var entry = dayMap[key]

            var maxRawY = temperatureYGridCount - (entry.maxTemp + temperatureIncrementDegrees)
            var maxY = maxRawY * temperatureIncrementPixels
            var minRawY = temperatureYGridCount - (entry.minTemp + temperatureIncrementDegrees)
            var minY = minRawY * temperatureIncrementPixels

            dailyExtremaModel.append({
                xPos: entry.maxIdx * sampleWidth,
                yPos: maxY,
                tempVal: entry.maxTemp,
                isMax: true
            })
            dailyExtremaModel.append({
                xPos: entry.minIdx * sampleWidth,
                yPos: minY,
                tempVal: entry.minTemp,
                isMax: false
            })
        }
    }

    function processMeteogramData() {

        dataArraySize = meteogramModel.count

        if (dataArraySize === 0) {
            dbgprint('model is empty -> clearing canvas and exiting')
            clearCanvas()
            return
        }

        var minValue = null
        var maxValue = null
        var maxWind = 0
        var i = 0

        for (i = 0; i < dataArraySize; i++) {
            var obj = meteogramModel.get(i)
            var value = obj.temperature
            if (minValue === null) {
                minValue = value
                maxValue = value
            } else {
                if (value < minValue) {
                    minValue = value
                }
                if (value > maxValue) {
                    maxValue = value
                }
            }
            var windKmh = obj.windSpeedMps * 3.6
            if (windKmh > maxWind) {
                maxWind = windKmh
            }
        }

        currentMinTemp = Math.round(minValue)
        currentMaxTemp = Math.round(maxValue)
        currentMaxWind = 70

        var tempRange = maxValue - minValue

        if (Math.abs(tempRange) > 19) {
            temperatureYGridCount = 35
        } else if (Math.abs(tempRange) > 34) {
            temperatureYGridCount = 41
        } else {
            temperatureYGridCount = 21
        }

        var mid = (maxValue - minValue) / 2 + minValue
        var halfSize = temperatureYGridCount / 2
        temperatureIncrementDegrees = Math.round(- (mid - halfSize))

        for (var i = 0; i <= 41; i++) {
            verticalGridModel.append({ num: i })
        }

        dbgprint(minValue)
        dbgprint(maxValue)
        dbgprint(mid)
        dbgprint(temperatureIncrementDegrees)
    }
}
